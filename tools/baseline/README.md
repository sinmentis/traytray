# Resource baseline harness

`build\bin\traytray-baseline.exe [--minutes 10] [--interval 1] [--label stock] [--out DIR] [--procs a.exe,b.exe]`
samples CPU% (share of whole machine), working set, private bytes, handles, GDI and USER objects for shell
processes in the current session (default: explorer, ShellHost, StartMenuExperienceHost, ShellExperienceHost,
SearchHost, TextInputHost, sihost, dwm, itself). Writes `baseline-<label>-<stamp>.csv` + `.md` to
`%LOCALAPPDATA%\TrayTray\baseline\`.

Re-summarize a CSV excluding disturbed windows (seconds since start):
`traytray-baseline --summarize <csv> --exclude 295-330`

Committed summaries: [results/](results/).
