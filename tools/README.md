# drm_hwcomposer tools

## import_mr.py

A tool to cherry-pick patches from upstream GitLab Merge Requests into the local repository.

### Usage

```bash
./tools/import_mr.py <MR_NUMBER>
```

### Functionality

1.  **Prefixing**: Automatically applies `UPSTREAM:`, `FROMGIT:`, or `BACKPORT:` prefixes based on MR status and conflict history.
2.  **Metadata**: Adds a link to the original MR and preserves the original upstream SHA.
3.  **Conflict Handling**: Pauses for manual resolution when conflicts occur, verifying that all conflict markers are removed before proceeding.
4.  **Remote Management**: Automatically identifies or prompts to add the upstream repository from GitLab.
