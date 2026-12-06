// Shared GitHub Project helpers for actions/github-script steps.
//
// Load with:
//   const project = require(`${process.env.GITHUB_WORKSPACE}/.github/scripts/project.js`);
//
// `github` is the authenticated Octokit instance github-script injects.

// Hallmark project (users/flwrenn/projects/12). Every project identifier lives
// here so a re-created field is one edit, not a hunt through workflow env blocks.
const PROJECT_ID = 'PVT_kwHOBh2HNc4BPjfG';
const STATUS_FIELD_ID = 'PVTSSF_lAHOBh2HNc4BPjfGzg97gkw';
const PR_OPEN_OPTION_ID = 'df73e18b';
const BACKLOG_OPTION_ID = 'f75ad846';
const END_DATE_FIELD_ID = 'PVTF_lAHOBh2HNc4BPjfGzg97glk';

const CLOSING_KEYWORD = /\b(?:close[sd]?|fix(?:e[sd])?|resolve[sd]?)\s+#(\d+)/gi;
const HTML_COMMENT = /<!--[\s\S]*?-->/g;

const PROJECT_ITEMS_QUERY = `
  query($nodeId: ID!) {
    node(id: $nodeId) {
      ... on Issue { projectItems(first: 10) { nodes { id project { id } } } }
      ... on PullRequest { projectItems(first: 10) { nodes { id project { id } } } }
    }
  }`;

const STATUS_OPTION = `
  fieldValueByName(name: "Status") {
    ... on ProjectV2ItemFieldSingleSelectValue { optionId }
  }`;

const ADD_ITEM_MUTATION = `
  mutation($projectId: ID!, $contentId: ID!) {
    addProjectV2ItemById(input: { projectId: $projectId, contentId: $contentId }) {
      item { id ${STATUS_OPTION} }
    }
  }`;

const ITEM_STATUS_QUERY = `
  query($itemId: ID!) {
    node(id: $itemId) {
      ... on ProjectV2Item { ${STATUS_OPTION} }
    }
  }`;

const SET_FIELD_MUTATION = `
  mutation($projectId: ID!, $itemId: ID!, $fieldId: ID!, $value: ProjectV2FieldValue!) {
    updateProjectV2ItemFieldValue(input: {
      projectId: $projectId
      itemId: $itemId
      fieldId: $fieldId
      value: $value
    }) { projectV2Item { id } }
  }`;

const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

// Issue numbers named by a closing keyword in the visible PR body.
// Text inside HTML comments is ignored so template hints never close anything.
function referencedIssues(body) {
  const visible = (body || '').replace(HTML_COMMENT, '');
  const numbers = [...visible.matchAll(CLOSING_KEYWORD)].map((m) => parseInt(m[1], 10));
  return [...new Set(numbers)];
}

// A transport hiccup is worth another attempt. A 401, 403, or 404 is a token or
// permission problem that the next four attempts would hit identically, so it
// fails immediately rather than sleeping 45s first.
function isTransient(error) {
  if (!error?.status) {
    return true;
  }
  return [429, 502, 503, 504].includes(error.status);
}

// The project item for an issue or PR node, or null when it is not in the project.
// Retries cover the delay between an item being created and the built-in
// "auto-add to project" automation picking it up.
async function findProjectItem(github, nodeId, { attempts = 1, baseDelayMs = 3000 } = {}) {
  let lastError = null;
  for (let attempt = 1; attempt <= attempts; attempt++) {
    try {
      const result = await github.graphql(PROJECT_ITEMS_QUERY, { nodeId });
      const nodes = result?.node?.projectItems?.nodes ?? [];
      const item = nodes.find((n) => n?.project?.id === PROJECT_ID);
      if (item) {
        return item;
      }
      lastError = null;
    } catch (error) {
      if (!isTransient(error)) {
        throw error;
      }
      lastError = error;
    }
    if (attempt < attempts) {
      await sleep(baseDelayMs * 2 ** (attempt - 1));
    }
  }
  if (lastError) {
    throw lastError;
  }
  return null;
}

// `value` is a ProjectV2FieldValue: { date }, { singleSelectOptionId }, { text }, ...
async function setFieldValue(github, itemId, fieldId, value) {
  await github.graphql(SET_FIELD_MUTATION, { projectId: PROJECT_ID, itemId, fieldId, value });
}

// The project item for an issue or PR node, added when the project lacks it.
// addProjectV2ItemById returns the existing item for a node already there.
// `status` is the item's Status option id, or null when it has none.
async function addProjectItem(github, nodeId) {
  const result = await github.graphql(ADD_ITEM_MUTATION, { projectId: PROJECT_ID, contentId: nodeId });
  const item = result.addProjectV2ItemById.item;
  return { id: item.id, status: item.fieldValueByName?.optionId ?? null };
}

async function setStatus(github, itemId, optionId) {
  await setFieldValue(github, itemId, STATUS_FIELD_ID, { singleSelectOptionId: optionId });
}

// Puts an opened PR in the project with Status PR Open, and returns the option
// ids that replaced PR Open along the way. The project's built-in workflows
// write Status a few seconds after an item is added, over a value set before
// they run, so the Status is read back and set again until the checks run out.
async function addPullRequest(github, nodeId, { checks = 3, delayMs = 3000 } = {}) {
  const item = await addProjectItem(github, nodeId);
  await setStatus(github, item.id, PR_OPEN_OPTION_ID);
  const overwritten = [];
  for (let check = 0; check < checks; check++) {
    await sleep(delayMs);
    const result = await github.graphql(ITEM_STATUS_QUERY, { itemId: item.id });
    const optionId = result?.node?.fieldValueByName?.optionId ?? null;
    if (optionId !== PR_OPEN_OPTION_ID) {
      overwritten.push(optionId);
      await setStatus(github, item.id, PR_OPEN_OPTION_ID);
    }
  }
  return overwritten;
}

// Puts an opened issue in the project with Status Backlog. An issue that
// already has a Status keeps it, so a run that starts after someone moved the
// issue does not send it back to Backlog.
async function addIssue(github, nodeId) {
  const item = await addProjectItem(github, nodeId);
  if (item.status === null) {
    await setStatus(github, item.id, BACKLOG_OPTION_ID);
  }
}

module.exports = {
  PROJECT_ID,
  STATUS_FIELD_ID,
  PR_OPEN_OPTION_ID,
  BACKLOG_OPTION_ID,
  END_DATE_FIELD_ID,
  referencedIssues,
  findProjectItem,
  setFieldValue,
  addPullRequest,
  addIssue,
};
