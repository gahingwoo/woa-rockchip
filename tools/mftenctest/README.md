# mftenctest

Finds out whether Windows and Edge use a hardware H.264 encoder that has no
certificate from Microsoft. It installs a stand-in encoder that records what
it is asked and returns grey pictures. It opens no device and needs no driver.

For tests only: while it is registered, programs may record grey video.

In an administrator prompt, in the folder of the artifact
`mftenctest-arm64`:

```
mftenctest register
mftenctest list
mftenctest encode out.h264
mftenctest record out.mp4
powershell -ExecutionPolicy Bypass -File edge-encode.ps1
mftenctest log
mftenctest unregister
```

- `list` prints every hardware H.264 encoder that Media Foundation returns,
  in general and for each graphics adapter. Edge asks per adapter.
- `match` is only needed when `list` finds the encoder for no adapter. It
  registers the encoder in every form that might tie it to one and leaves
  the first that works in place. It also writes below the adapter's driver
  key and may set `EnableEncoders` for a moment, and undoes both.
- `trace.ps1` lists the registry keys that Media Foundation reads during the
  search.
- `record` lets the MP4 writer of Windows choose the encoder. The input is a
  moving pattern: a grey `out.mp4` was made by the test encoder.
- `edge-encode.ps1` needs a signed-in desktop and takes up to six minutes.
  It starts Edge four times with new profiles and different switches, and
  ends with a table and a verdict. The details are in `edge-out`.
- `log` shows every program that loaded the encoder and what it asked for.
  The files are in `C:\ProgramData\rkenctest`.
- `unregister` removes the encoder, its folder and its logs.

The encoder is GPL-2.0-or-later. `run.sh` checks the grey stream on Linux with
ffmpeg.
