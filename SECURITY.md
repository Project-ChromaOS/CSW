# Security Policy

## Security Model

Windows programs running inside **ChromaOS Subsystem for Windows (CSW)** execute as ordinary Linux processes with the privileges of the invoking user (`$USER`), and nothing more.

Inside the subsystem, CSW does **not** enforce Windows security boundaries: NTFS ACLs, restricted tokens, integrity levels, and AppContainer sandboxes are emulated for API compatibility rather than enforced as isolation boundaries. Your Linux home directory is mapped to `D:\` by default.

**Do not run untrusted Windows executables inside CSW.**

## Reporting a Vulnerability

Please report security issues privately via GitHub's **Report a vulnerability** feature on the [Project-ChromaOS/CSW Security page](https://github.com/Project-ChromaOS/CSW/security) rather than opening a public issue.
