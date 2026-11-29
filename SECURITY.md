# Security policy

TrayTray loads code into `explorer.exe` and `ShellHost.exe`. Security issues therefore matter more here than in a typical desktop utility. Examples include privilege escalation through the injector, the named pipe or the shared-memory sections, and loading of untrusted DLLs or symbol files.

## Reporting a vulnerability

Do not open a public issue. Report privately through [GitHub security advisories](https://github.com/sinmentis/traytray/security/advisories/new).

Please include the affected version, your Windows build, and steps to reproduce. You should get a response within 7 days.

## Supported versions

Only the latest release receives fixes.
