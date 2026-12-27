# Contributing

## Commit messages

Every new commit must explain the change in its first line. Use this format:

```text
<type>(<scope>): <short imperative summary>
```

Use a lowercase type such as `feat`, `fix`, `docs`, `test`, `refactor`,
`build`, `chore` or `release`. Keep the summary specific and concise. The
scope is optional, but the summary must say what changed and why it matters.

Examples:

```text
fix(nvjpeg2k): preserve frame-threaded system-memory synchronization
docs(release): sync release note formatting with GitHub
release(v3.2.7): publish verified Windows package
```

Do not use generic messages such as `Release v3.2.7`, `Sync project tooling`,
`update`, or `fix`. The repository release workflow rejects those messages
when it creates a commit automatically.

For a change that needs context, add a body with these points:

- what problem was found;
- what changed and which files are affected;
- which tests or release checks passed;
- any compatibility or follow-up detail that a maintainer needs.

Before pushing, inspect the history with `git log --oneline -5` and confirm
that the message describes the actual diff.
