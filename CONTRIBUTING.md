# How to help

Small things are welcome, and you need no board for most of them.

## Small tasks

- **Try it on a board** and open an
  [issue](https://github.com/gahingwoo/woa-rockchip/issues/new): which board,
  which Windows build, what worked and what did not. A failure is as useful
  as a success.
- **Translate a page.** An English page `X.md` can have a Chinese twin
  `X.zh-CN.md`. [docs/dev/crashdump.md](docs/dev/crashdump.md) and
  [docs/dev/wifi.md](docs/dev/wifi.md) have none yet.
- **Report a board test** in the table: change `docs/dev/status.toml`, run
  `python3 tools/status-table.py` and commit both.
- **Correct a page** that was wrong or unclear when you followed it. The
  pencil on GitHub is enough, no clone needed.
- **Test a piece of driver logic on Linux.**
  `drivers/usb/rkusbcpd/test` shows how: plain C, `make run`, no Windows.

For something larger, open an issue first, so that nobody does it twice.

## Pull requests

- One topic, against `main`. A draft is fine, and so is an unfinished one
  with a question.
- Say whether it ran on a board: which one, which Windows build, what you
  saw. "Not tested on a board" is fine too.
- Name the source of code or register values from elsewhere (Linux, a
  manual).
- You stay the author of your commits.

`contributor / check` runs by itself and takes a few minutes. If it is red,
the summary of its run says what to do. For your first pull request a
maintainer has to start it, so it may wait a while.

A change of `drivers/` also builds the driver package. You need no Windows
toolchain: download `rk3576-drivers-arm64` from that run.

Sign-off (`git commit -s`, the
[Developer Certificate of Origin](https://developercertificate.org/)) is
asked for but does not fail the check. `git rebase --signoff origin/main` adds
it later.
