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
mftenctest match
mftenctest encode out.h264
mftenctest record out.mp4
powershell -ExecutionPolicy Bypass -File edge-encode.ps1
mftenctest log
mftenctest unregister
```

- `list` prints every hardware H.264 encoder that Media Foundation returns,
  in general and for each graphics adapter. Edge asks per adapter.
- `match` registers the encoder in every form that might tie it to an adapter
  and leaves the first one that works in place. Then run `edge-encode.ps1`.
  It also writes below the adapter's driver key and sets `EnableEncoders`
  for a moment, and undoes both.
- `trace.ps1` lists the registry keys that Media Foundation reads during the
  search.
- `record` lets the MP4 writer of Windows choose the encoder. The input is a
  moving pattern: a grey `out.mp4` was made by the test encoder.
- `edge-encode.ps1` needs a signed-in desktop. It uses an Edge profile of its
  own and saves `edge.h264`.
- `log` shows every program that loaded the encoder and what it asked for.
  The files are in `C:\ProgramData\rkenctest`.
- `unregister` removes the encoder, its folder and its logs.

The encoder is MIT licensed. `run.sh` checks the grey stream on Linux with
ffmpeg.
