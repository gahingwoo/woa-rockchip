# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (c) 2026, Jiaxing Hu
"""PWM on the 40-pin header through Microsoft's PWM interface (pwm.h), as
the rk3xpwm driver implements it.  Standard library only.

    from rkpwm import Pwm
    with Pwm.open() as p:          # first PWM channel found
        p.set_frequency(1000)
        p.set_duty(0.25)
        p.start()
"""
import ctypes

GUID_PWM = "{60824B4C-EED1-4C9C-B49C-1B961461A819}"
PIN_SUFFIX = "\\0"   # pin 0 of the controller; to check on a board
PERCENTAGE_MAX = 2**64 - 1
PS_PER_SECOND = 10**12


def ctl_code(device, function, method, access):
    return (device << 16) | (access << 14) | (function << 2) | method


# FILE_DEVICE_CONTROLLER 4, METHOD_BUFFERED 0, METHOD_NEITHER 3,
# FILE_ANY_ACCESS 0, FILE_WRITE_DATA 2; function numbers from pwm.h.
IOCTL_GET_INFO = ctl_code(4, 0, 0, 0)
IOCTL_GET_ACTUAL_PERIOD = ctl_code(4, 1, 0, 0)
IOCTL_SET_DESIRED_PERIOD = ctl_code(4, 2, 0, 2)
IOCTL_PIN_SET_DUTY = ctl_code(4, 101, 0, 2)
IOCTL_PIN_START = ctl_code(4, 104, 3, 2)
IOCTL_PIN_STOP = ctl_code(4, 105, 3, 2)


def hz_to_period_ps(hz):
    if not hz > 0:
        raise ValueError("frequency must be above 0")
    return round(PS_PER_SECOND / hz)


def fraction_to_percentage(fraction):
    if not 0.0 <= fraction <= 1.0:
        raise ValueError("duty must be between 0.0 and 1.0")
    return min(PERCENTAGE_MAX, int(fraction * PERCENTAGE_MAX))


def servo_duty(pulse_ms, hz=50):
    """Duty (0.0 to 1.0) for a pulse of pulse_ms at hz."""
    duty = pulse_ms / 1000.0 * hz
    if not 0.0 <= duty <= 1.0:
        raise ValueError("pulse does not fit in the period")
    return duty


def _interfaces():
    import uuid
    from ctypes import wintypes
    setupapi = ctypes.WinDLL("setupapi", use_last_error=True)

    class GUID(ctypes.Structure):
        _fields_ = [("b", ctypes.c_ubyte * 16)]

    class IFDATA(ctypes.Structure):
        _fields_ = [("cbSize", wintypes.DWORD), ("guid", GUID),
                    ("Flags", wintypes.DWORD), ("Reserved", ctypes.c_void_p)]

    guid = GUID()
    ctypes.memmove(guid.b, uuid.UUID(GUID_PWM).bytes_le, 16)
    setupapi.SetupDiGetClassDevsW.restype = ctypes.c_void_p
    # DIGCF_PRESENT | DIGCF_DEVICEINTERFACE
    h = setupapi.SetupDiGetClassDevsW(ctypes.byref(guid), None, None, 0x12)
    if h in (None, ctypes.c_void_p(-1).value):
        return []
    h = ctypes.c_void_p(h)
    paths, i = [], 0
    while True:
        d = IFDATA()
        d.cbSize = ctypes.sizeof(IFDATA)
        if not setupapi.SetupDiEnumDeviceInterfaces(
                h, None, ctypes.byref(guid), i, ctypes.byref(d)):
            break
        need = wintypes.DWORD()
        setupapi.SetupDiGetDeviceInterfaceDetailW(
            h, ctypes.byref(d), None, 0, ctypes.byref(need), None)
        buf = ctypes.create_string_buffer(need.value)
        # cbSize of SP_DEVICE_INTERFACE_DETAIL_DATA_W on 64-bit Windows
        ctypes.cast(buf, ctypes.POINTER(wintypes.DWORD))[0] = 8
        if setupapi.SetupDiGetDeviceInterfaceDetailW(
                h, ctypes.byref(d), buf, need, None, None):
            paths.append(ctypes.wstring_at(ctypes.addressof(buf) + 4))
        i += 1
    setupapi.SetupDiDestroyDeviceInfoList(h)
    return paths


class Pwm:
    def __init__(self, path):
        from ctypes import wintypes
        self._k = ctypes.WinDLL("kernel32", use_last_error=True)
        self._k.CreateFileW.restype = ctypes.c_void_p
        self._k.CreateFileW.argtypes = [
            wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p,
            wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p]
        self._k.DeviceIoControl.argtypes = [
            ctypes.c_void_p, wintypes.DWORD, ctypes.c_void_p, wintypes.DWORD,
            ctypes.c_void_p, wintypes.DWORD, ctypes.c_void_p, ctypes.c_void_p]
        self._k.CloseHandle.argtypes = [ctypes.c_void_p]
        self.path = path
        self._pin = None
        # GENERIC_READ | GENERIC_WRITE, share read and write, OPEN_EXISTING
        self._ctl = self._open(path, 3)
        self._pin = self._open(path + PIN_SUFFIX, 0)

    def _open(self, path, share):
        h = self._k.CreateFileW(path, 0xC0000000, share, None, 3, 0, None)
        if h in (None, ctypes.c_void_p(-1).value):
            raise ctypes.WinError(ctypes.get_last_error())
        return h

    def _ioctl(self, handle, code, inval=None, out=None):
        n = ctypes.c_ulong()
        ok = self._k.DeviceIoControl(
            handle, code,
            ctypes.byref(inval) if inval is not None else None,
            ctypes.sizeof(inval) if inval is not None else 0,
            ctypes.byref(out) if out is not None else None,
            ctypes.sizeof(out) if out is not None else 0,
            ctypes.byref(n), None)
        if not ok:
            raise ctypes.WinError(ctypes.get_last_error())

    @staticmethod
    def list():
        return _interfaces()

    @classmethod
    def open(cls, which=0):
        """which: index, or part of the interface path."""
        paths = _interfaces()
        if not paths:
            raise RuntimeError(
                "no PWM channel found: turn on '40-pin GPIO/I2C/SPI for "
                "apps' in the firmware setup and install rk3xpwm")
        if isinstance(which, int):
            return cls(paths[which])
        for p in paths:
            if which.lower() in p.lower():
                return cls(p)
        raise RuntimeError("no PWM channel matches %r" % which)

    def set_frequency(self, hz):
        want = ctypes.c_ulonglong(hz_to_period_ps(hz))
        got = ctypes.c_ulonglong()
        self._ioctl(self._ctl, IOCTL_SET_DESIRED_PERIOD, want, got)
        return PS_PER_SECOND / got.value

    def set_duty(self, fraction):
        v = ctypes.c_ulonglong(fraction_to_percentage(fraction))
        self._ioctl(self._pin, IOCTL_PIN_SET_DUTY, v)

    def start(self):
        self._ioctl(self._pin, IOCTL_PIN_START)

    def stop(self):
        self._ioctl(self._pin, IOCTL_PIN_STOP)

    def close(self):
        for h in (self._pin, self._ctl):
            if h:
                self._k.CloseHandle(h)
        self._pin = self._ctl = None

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        try:
            self.stop()
        except OSError:
            pass
        self.close()
