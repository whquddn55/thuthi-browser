# The engine

The official builds of CEF leave out H.264, AAC and HEVC, the formats of most video on the web. This folder builds the
same version with them, from the official sources of CEF and Chromium, on the runners of GitHub.

- `CEF_VERSION`: the version, as in the names of the official archives. Changing it starts `.github/workflows/engine.yml`.
- `build.sh`: one stage of the work. A job may run for six hours, so a build is a chain of jobs that hand the half-built
  tree to each other (`engine-platform.yml`). `platforms/` and `lib/` hold what differs between the systems.
- The engines end up as artifacts of the run, `cef-distrib-<platform>`. The objects are kept for 90 days, so that the next
  version of the same branch builds only what changed.

It takes 8 hours (Linux) to 20 hours (macOS x64).

When the version changes, check what the branch needs in
<https://chromiumembedded.github.io/cef/branches_and_building>: `XCODE_VERSION` in `lib/macos.sh`, the Windows SDK in
`lib/windows.sh`.

The scripts come from <https://github.com/KodeinKoders/BoCEFwPC> (MIT, see `LICENSE`). Taken out: whatever makes a tag or a
release. The formats are covered by patents in many countries; whoever hands out the engine is responsible for them.
