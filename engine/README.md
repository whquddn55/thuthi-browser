# The engine

The official builds of CEF do not play H.264 and AAC, the formats of most video on the web. This folder builds the same
version so that it does, from the official sources of CEF and Chromium, on the runners of GitHub.

The formats are covered by patents in many countries, and whoever hands out a decoder is responsible for that. Windows and
macOS have their own decoders, so the engines for them know the formats and carry no decoder (`OWN_DECODERS=false`).
Chromium does this for H.264 already; `patches/system_decoders.patch` does it for AAC.

On Linux there is no such thing to count on. `linux64` carries FFmpeg's decoders; it is for one's own computer and must not be published.
`linux64-ffmpeg` carries none and has FFmpeg as a file of its own, `libffmpeg.so`, which the user's computer replaces by
Canonical's, with the decoders (`packaging/get-codecs.sh`).

On Windows and macOS H.264 is decoded by the graphics card only. The build machines of GitHub are virtual and say "video no": Windows has no
card there, and Chromium's sandbox for the GPU process lets a virtual Mac at its decoder only from 159 on (Chrome 158 does
not get it either; with `--disable-gpu-sandbox` it plays).

- `CEF_VERSION`: the version, as in the names of the official archives.
- `BUILD_NOW`: the platforms to build. Changing it starts `.github/workflows/engine.yml`.
  To carry on from the tree that a stopped build left (kept for seven days):
  `{"platforms": ["macosarm64"], "resume_run": "<run id>", "resume_part": "02"}`.
- `build.sh`: one stage of the work. A job may run for six hours, so a build is a chain of jobs that hand the half-built
  tree to each other (`engine-platform.yml`). `platforms/` and `lib/` hold what differs between the systems.
- The engines end up as artifacts of the run, `cef-distrib-<platform>`. The objects are kept for 90 days, so that the next
  version of the same branch builds only what changed.

It takes 8 hours (Linux) to 20 hours (macOS x64).

When the version changes, get the numbers for `packaging/get-codecs.sh` with `find-codecs.py`, and check what the branch
needs in
<https://chromiumembedded.github.io/cef/branches_and_building>: `XCODE_VERSION` in `lib/macos.sh`, the Windows SDK in
`lib/windows.sh`.

The scripts come from <https://github.com/KodeinKoders/BoCEFwPC> (MIT, see `LICENSE`). Taken out: whatever makes a tag or a
release.
