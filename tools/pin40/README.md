# pin40: GPIO, I2C and PWM from PowerShell

English | [简体中文](README.zh-CN.md)

Windows PowerShell 5.1 scripts for the 40-pin header. `gpio-blink.ps1` and
`i2c-scan.ps1` need the firmware's "40-pin GPIO/I2C/SPI for apps" option,
`pwm.ps1` needs "40-pin PWM". Pin numbers and names are in [docs/pin40.md](../../docs/pin40.md).

```
powershell -ExecutionPolicy Bypass -File gpio-blink.ps1 -List
powershell -ExecutionPolicy Bypass -File gpio-blink.ps1 -Pin 0 -Count 10 -PeriodMs 500
powershell -ExecutionPolicy Bypass -File gpio-blink.ps1 -Pin 3 -Read
powershell -ExecutionPolicy Bypass -File i2c-scan.ps1
powershell -ExecutionPolicy Bypass -File i2c-scan.ps1 -Bus I2C7
powershell -ExecutionPolicy Bypass -File pwm.ps1
powershell -ExecutionPolicy Bypass -File pwm.ps1 -Name PWM14 -Hz 1000 -Duty 25
```

`gpio-blink.ps1` leaves the pin as an input when it ends. `i2c-scan.ps1`
lists the I2C and SPI buses, then reads one byte from every 7-bit address
of one bus. Use `powershell.exe`, not PowerShell 7: PowerShell 7 cannot
load WinRT types.
