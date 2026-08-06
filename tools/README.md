# drm_hwcomposer tools

## import_mr.py

A tool to cherry-pick patches from upstream GitLab Merge Requests into the local repository.

### Usage

```bash
./tools/import_mr.py <MR_NUMBER>
```

### Functionality

1.  **Prefixing**: Automatically applies `UPSTREAM:`, `FROMGIT:`, or `BACKPORT:` prefixes based on MR status and conflict history.
2.  **Metadata**: Appends necessary trailers such as `Test: TreeHugger` and `Merged-In: <MR_URL>`.
3.  **Interactive Bug ID**: Interactively prompts the user via the terminal for a Bug ID to append as a `Bug:` trailer.
4.  **Conflict Handling**: Pauses for manual resolution when conflicts occur, verifying that all conflict markers are removed before proceeding.
5.  **Remote Management**: Automatically fetches the MR branch directly from the upstream repository on GitLab.
