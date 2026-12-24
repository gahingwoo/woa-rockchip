# Sound

English | [简体中文](sound.zh-CN.md)

The [driver package](update.md) installs everything. Choose the output in
the taskbar's sound menu.

| Output or input | Boards |
|---|---|
| HDMI | all but the TaishanPi 1M |
| Headphone jack | TaishanPi 3M, TaishanPi 4M, ROCK 4D |
| Speaker | TaishanPi 1M |
| Microphone on the jack | TaishanPi 3M, ROCK 4D |
| Bluetooth headphones | TaishanPi 4M |

- HDMI sound comes only while the graphics driver drives HDMI. On a
  TaishanPi 3M with the DSI screen connected, see [display](display.md#dsi-screen-and-hdmi).
- On the ROCK 4D Windows does not notice when headphones are plugged in:
  choose them by hand.
- A USB sound device works with Windows' own driver.

No sound: choose the output again. After a driver update Windows may still
point at the old one.
