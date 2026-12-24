#!/usr/bin/env python3
# pagedcode.py - is anything that Windows may call at DISPATCH_LEVEL or above,
# or when the device comes back to D0, in a paged section?
#
#   pagedcode.py [--known known.txt] <folder> ...    each folder is one driver
#   pagedcode.py [--known known.txt] --each drivers  every drivers/<class>/<name>
#   pagedcode.py --selftest
#
# It starts from the routines the driver hands to Windows:
#   PortCls   an event handler (PCPFNEVENT_HANDLER) "must reside in nonpaged
#             memory" (Microsoft Learn), GetPosition may run at DISPATCH_LEVEL
#   raised    interrupt routines, their enable and disable routines, DPCs,
#             timers, completion routines, ExRegisterCallback routines, the
#             callbacks of NetAdapterCx queues, SpbCx, GpioClx, Storport and
#             sdport that run at DISPATCH_LEVEL or above; found by their role
#             type (EVT_WDF_INTERRUPT_ISR Name;) or by where they are handed
#             over (WDF_INTERRUPT_CONFIG_INIT, KeInitializeDpc, ...)
#   lock      what a function calls between taking a spin lock and giving it
#             back
#   resume    EvtDeviceD0Entry and the others that run when the device
#             returns to D0: "You should not make this callback function
#             pageable" (Microsoft Learn)
# and follows what they call within the driver. A function is paged when it is
# under #pragma code_seg("PAGE"), in #pragma alloc_text(PAGE, ...), declared
# with __declspec(code_seg("PAGE")), or has PAGED_CODE(). INIT counts too:
# that memory is gone after DriverEntry.
# The same routines may not take paged pool either, and data in a paged
# section (#pragma data_seg, const_seg, bss_seg) is reported wherever it is:
# who reads a variable is not followed here.
#
# csaudiork3x's jack event handler was under #pragma code_seg("PAGE"): a blue
# screen 0xD1 when the headphone endpoint went away while that page was not
# in memory, and no trouble otherwise.
#
# It reads text and follows names within a folder, as isr.py does. A timer
# with ExecutionLevel passive and an interrupt with PassiveHandling are left
# out: those run at PASSIVE_LEVEL.
#
# SPDX-License-Identifier: GPL-2.0-only

import glob
import os
import re
import sys

PORTCLS = re.compile(r'\bPPCEVENT_REQUEST\b|\bKSAUDIO_POSITION\s*\*')
WORDS = {'if', 'for', 'while', 'switch', 'return', 'sizeof'}

# role types of routines that run at DISPATCH_LEVEL or above
RAISED_TYPES = (
    r'EVT_WDF_INTERRUPT_(?:ISR|DPC|SYNCHRONIZE|ENABLE|DISABLE)|EVT_WDF_DPC|EVT_WDF_REQUEST_COMPLETION_ROUTINE|'
    r'KDEFERRED_ROUTINE|KSERVICE_ROUTINE|KMESSAGE_SERVICE_ROUTINE|KSYNCHRONIZE_ROUTINE|IO_DPC_ROUTINE|'
    r'IO_COMPLETION_ROUTINE|CALLBACK_FUNCTION|'
    r'EVT_PACKET_QUEUE_(?:ADVANCE|CANCEL|SET_NOTIFICATION_ENABLED)|EVT_NET_ADAPTER_RETURN_RX_BUFFER|'
    r'EVT_SPB_CONTROLLER_(?:READ|WRITE|SEQUENCE|OTHER|LOCK|UNLOCK)|'
    r'GPIO_CLIENT_(?:READ_PINS(?:_MASK)?|WRITE_PINS(?:_MASK)?|MASK_INTERRUPTS|UNMASK_INTERRUPT|'
    r'QUERY_ACTIVE_INTERRUPTS|CLEAR_ACTIVE_INTERRUPTS|QUERY_ENABLED_INTERRUPTS|RECONFIGURE_INTERRUPT)|'
    r'HW_STARTIO|HW_BUILDIO|HW_INTERRUPT|HW_MESSAGE_SIGNALED_INTERRUPT_ROUTINE|HW_DPC_ROUTINE|HW_RESET_BUS|'
    r'HW_ADAPTER_CONTROL|HW_TIMER(?:_EX)?|'
    r'SDPORT_(?:INTERRUPT|ISSUE_REQUEST|REQUEST_DPC|GET_RESPONSE|TOGGLE_EVENTS|CLEAR_EVENTS)')
RESUME_TYPES = (r'EVT_WDF_DEVICE_D0_ENTRY(?:_POST_INTERRUPTS_ENABLED)?|EVT_WDF_DEVICE_SELF_MANAGED_IO_RESTART|'
                r'EVT_WDF_DEVICE_DISARM_WAKE_FROM_S[0X]|EVT_WDF_IO_QUEUE_IO_RESUME')
# where a routine is handed over: pattern whose groups name routines, kind,
# and the word that says it runs at PASSIVE_LEVEL after all
A = r'\s*&?\s*(\w+)'
HANDED = [
    (r'WDF_INTERRUPT_CONFIG_INIT\s*\([^,;]+,' + A + r'\s*,' + A, 'raised', 'PassiveHandling'),
    (r'\bEvtInterrupt(?:Isr|Dpc|Enable|Disable)\s*=' + A, 'raised', 'PassiveHandling'),
    (r'WDF_TIMER_CONFIG_INIT(?:_PERIODIC)?\s*\([^,;]+,' + A, 'raised', 'WdfExecutionLevelPassive'),
    (r'WDF_DPC_CONFIG_INIT\s*\([^,;]+,' + A, 'raised', None),
    (r'KeInitialize(?:Threaded)?Dpc\s*\([^,;]+,' + A, 'raised', None),
    (r'IoSetCompletionRoutine\s*\([^,;]+,' + A, 'raised', None),
    (r'IoSetCompletionRoutineEx\s*\([^,;]+,[^,;]+,' + A, 'raised', None),
    (r'WdfRequestSetCompletionRoutine\s*\([^,;]+,' + A, 'raised', None),
    (r'WdfInterruptSynchronize\s*\([^,;]+,' + A, 'raised', 'PassiveHandling'),
    (r'KeSynchronizeExecution\s*\([^,;]+,' + A, 'raised', None),
    (r'ExRegisterCallback\s*\([^,;]+,' + A, 'raised', None),
    (r'\b(?:Message)?ServiceRoutine\s*=' + A, 'raised', None),
    (r'\bRegisterInterrupt\s*\([^,;]+,' + A + r'\s*,' + A, 'raised', None),
    (r'\bEvtDeviceD0Entry(?:PostInterruptsEnabled)?\s*=' + A, 'resume', None),
    (r'\bEvtDeviceSelfManagedIoRestart\s*=' + A, 'resume', None),
    (r'\bEvtDeviceDisarmWakeFromS[0x]\s*=' + A, 'resume', None),
]
LOCK = re.compile(r'\b(?:KeAcquireSpinLock\w*|KeAcquireInStackQueuedSpinLock\w*|KeAcquireInterruptSpinLock|'
                  r'WdfSpinLockAcquire|NdisAcquireSpinLock|NdisDprAcquireSpinLock|KeRaiseIrql\w*|'
                  r'StorPortAcquireSpinLock)\s*\(')
UNLOCK = re.compile(r'\b(?:KeReleaseSpinLock\w*|KeReleaseInStackQueuedSpinLock\w*|KeReleaseInterruptSpinLock|'
                    r'WdfSpinLockRelease|NdisReleaseSpinLock|NdisDprReleaseSpinLock|KeLowerIrql|'
                    r'StorPortReleaseSpinLock)\s*\(')
WHY = {'portcls': 'PortCls may call it at DISPATCH_LEVEL', 'raised': 'runs at DISPATCH_LEVEL or above',
       'lock': 'called with a spin lock held', 'resume': 'runs when the device returns to D0'}
SEG = r'(?:__declspec\s*\(\s*code_seg\s*\(\s*"(?:PAGE|INIT)\w*"\s*\)\s*\)|\bPAGED_CODE_SEG\b|\bINIT_CODE_SEG\b)'


def clean(text):
    keep = lambda m: '\n' * m[0].count('\n') + ' '
    text = re.sub(r'/\*.*?\*/|//[^\n]*', keep, text, flags=re.S)
    # a macro that is defined to be a section is no use of the section
    return re.sub(r'#\s*define[^\n]*(?:\\\n[^\n]*)*', keep, text)


def declared(text):
    """Names declared or defined with __declspec(code_seg("PAGE")) in front."""
    out = set()
    for m in re.finditer(SEG + r'([^;{]*)[;{]', text):
        rest = m[1]
        while (flat := re.sub(r'\([^()]*\)', ' ', rest)) != rest:
            rest = flat
        names = [n for n in re.findall(r'[A-Za-z_]\w*', rest) if n != 'const']
        if names:
            out.add(names[-1])
    return out


def functions(text):
    """(name, parameters, body, paged) of each function at the outer level."""
    text = clean(text)
    marks = [(m.start(), bool(re.search(r'"(?:PAGE|INIT)', m[1])))
             for m in re.finditer(r'#pragma\s+code_seg\s*\(([^)]*)\)', text)]
    text = re.sub(r'#pragma[^\n]*', lambda m: ' ' * len(m[0]), whole := text)
    alloc = set(re.findall(r'#pragma\s+alloc_text\s*\(\s*"?(?:PAGE|INIT)\w*"?\s*,\s*(\w+)', whole))
    for m in re.finditer(r'(?:\b\w+::)?(~?\w+)\s*\(([^;{}]*?)\)\s*(?:const\s*)?\{', text):
        name = m[1]
        if name in WORDS or text.count('{', 0, m.start()) != text.count('}', 0, m.start()):
            continue
        depth, i = 1, m.end()
        while depth and i < len(text):
            depth += {'{': 1, '}': -1}.get(text[i], 0)
            i += 1
        seg = [p for at, p in marks if at < m.start()]
        yield name, m[2], text[m.end():i], (bool(seg) and seg[-1]) or name in alloc


def held(body):
    """Names called between taking a spin lock and giving it back."""
    out, at = set(), 0
    while m := LOCK.search(body, at):
        end = UNLOCK.search(body, m.end())
        at = end.end() if end else len(body)
        out |= set(re.findall(r'\b(\w+)\s*\(', body[m.end():end.start() if end else at]))
    return out


def check(files):
    """files: {name: text}. (problems, number of roots)."""
    known, roots, paged_names = {}, {}, set()
    problems = set()
    for f, t in files.items():
        t = clean(t)
        paged_names |= declared(t)
        # nothing here follows who reads a variable: paged data is not allowed at all
        for m in re.finditer(r'#pragma\s+(?:data|const|bss)_seg\s*\([^)]*"(?:PAGE|INIT)\w*"', t):
            problems.add(f'{os.path.basename(f)}: {" ".join(m[0].split())}) puts data in a paged section')
        for kind, types in (('raised', RAISED_TYPES), ('resume', RESUME_TYPES)):
            for m in re.finditer(r'\b(?:' + types + r')\s+(\w+)\s*;', t):
                roots.setdefault(m[1], kind)
        for pattern, kind, unless in HANDED:
            for m in re.finditer(pattern, t):
                if unless and unless in t[m.end():m.end() + 800]:
                    continue
                for name in m.groups():
                    roots.setdefault(name, kind)
    for f, t in files.items():
        for name, args, body, paged in functions(t):
            known.setdefault(name, []).append((f, args, body, paged or name in paged_names))
            if PORTCLS.search(args):
                roots[name] = 'portcls'
            for c in held(body):
                roots.setdefault(c, 'lock')
    # one definition, as below; the routines Windows gets are named in full
    roots = {n: k for n, k in roots.items() if n in known and (k != 'lock' or len(known[n]) == 1)}
    for root in sorted(roots):
        todo, seen = [(root,)], set()
        while todo:
            path = todo.pop()
            if path[-1] in seen:
                continue
            seen.add(path[-1])
            for f, _, body, paged in known[path[-1]]:
                if paged or 'PAGED_CODE' in body:
                    problems.add(f'{os.path.basename(f)}: {" > ".join(path)} is paged code ({WHY[roots[root]]})')
                if roots[root] != 'resume' and re.search(r'\bPagedPool\w*|\bPOOL_FLAG_PAGED\b', body):
                    problems.add(f'{os.path.basename(f)}: {" > ".join(path)} takes paged pool ({WHY[roots[root]]})')
                for c in re.findall(r'\b(\w+)\s*\(', body):
                    # one definition: a method name of several classes says nothing
                    if c in known and len(known[c]) == 1:
                        todo.append(path + (c,))
    return sorted(problems), len(roots)


def selftest():
    src = '''#pragma code_seg("PAGE")
void Other(int a) { PAGED_CODE(); }
VOID C::Add(PKSEVENT_ENTRY e) { x(e); }
#pragma code_seg()
NTSTATUS Handler(_In_ PPCEVENT_REQUEST r) { if (r) { p->Add(r->EventEntry); } return 0; }
'''
    why = ' (PortCls may call it at DISPATCH_LEVEL)'
    assert check({'a.cpp': src}) == (['a.cpp: Handler > Add is paged code' + why], 1), check({'a.cpp': src})
    assert 'a.cpp: Handler is paged code' + why in check({'a.cpp': src.replace('#pragma code_seg()\n', '')})[0]
    assert check({'a.cpp': src.replace('p->Add', 'p->Else')}) == ([], 1)

    # KMDF, in C: every way to be paged, every way to be a root
    c = '''#define PAGED_CODE_SEG __declspec(code_seg("PAGE"))
EVT_WDF_INTERRUPT_ISR Isr;
#pragma alloc_text(INIT, DriverEntry)
#pragma alloc_text(PAGE, Add)
#pragma alloc_text(PAGE, Helper)
static void Helper(int a) { a++; }
static void Bare(int a) { PAGED_CODE(); a++; }
BOOLEAN Isr(WDFINTERRUPT i, ULONG m) { Helper(1); return TRUE; }
VOID Dpc(WDFINTERRUPT i, WDFOBJECT o) { }
VOID Tick(WDFTIMER t) { Bare(1); }
VOID Slow(WDFTIMER t) { Bare(1); }
NTSTATUS D0Entry(WDFDEVICE d, WDF_POWER_DEVICE_STATE s) { Helper(2); return 0; }
NTSTATUS D0Exit(WDFDEVICE d, WDF_POWER_DEVICE_STATE s) { Helper(3); return 0; }
static void Locked(PCTX c) { WdfSpinLockAcquire(c->Lock); Helper(4); WdfSpinLockRelease(c->Lock); Bare(5); }
NTSTATUS Add(WDFDRIVER d, PWDFDEVICE_INIT i) {
    WDF_INTERRUPT_CONFIG_INIT(&ic, Isr, Dpc);
    WDF_TIMER_CONFIG_INIT(&tc, Tick);
    WdfTimerCreate(&tc, &a, &t);
    pad(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29);
    pad(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29);
    pad(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29);
    pad(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29);
    pad(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29);
    pad(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29);
    pad(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29);
    WDF_TIMER_CONFIG_INIT(&tc, Slow);
    a.ExecutionLevel = WdfExecutionLevelPassive;
    pnp.EvtDeviceD0Entry = D0Entry;
    pnp.EvtDeviceD0Exit = D0Exit;
    return 0;
}
'''
    raised, lock, resume = (f' ({WHY[k]})' for k in ('raised', 'lock', 'resume'))
    want = ['a.c: D0Entry > Helper is paged code' + resume,
            'a.c: Helper is paged code' + lock,
            'a.c: Isr > Helper is paged code' + raised,
            'a.c: Tick > Bare is paged code' + raised]
    got = check({'a.c': c})
    assert got == (want, 5), got       # Isr, Dpc, Tick, D0Entry, Helper; not Slow, D0Exit, Add, Bare
    assert check({'a.c': c.replace('#pragma alloc_text(PAGE, Helper)\n', '')})[0] == want[3:]

    pool = 'VOID Dpc(WDFDPC d) { p = ExAllocatePool2(POOL_FLAG_PAGED, 8, 1); }\nvoid f(void) { KeInitializeDpc(&d, Dpc, 0); }\n'
    assert check({'a.c': pool}) == (['a.c: Dpc takes paged pool' + raised], 1), check({'a.c': pool})
    data = '#pragma data_seg("PAGEDATA")\nint t[4];\n#pragma data_seg()\n'
    assert check({'a.c': data}) == (['a.c: #pragma data_seg("PAGEDATA") puts data in a paged section'], 0), check({'a.c': data})

    # C++, the section on the declaration in a header
    h = '__declspec(code_seg("PAGE"))\nEVT_WDF_DEVICE_D0_ENTRY DeviceD0Entry;\nEVT_WDF_DPC Later;\n'
    cpp = ('NTSTATUS DeviceD0Entry(WDFDEVICE d, WDF_POWER_DEVICE_STATE s) { return 0; }\n'
           'PAGED_CODE_SEG\nvoid Later(WDFDPC d) { }\n')
    got = check({'a.h': h, 'a.cpp': cpp})
    assert got == (['a.cpp: DeviceD0Entry is paged code' + resume, 'a.cpp: Later is paged code' + raised], 2), got
    print('pagedcode.py: self-test passed')


def main():
    a, accepted = sys.argv[1:], []
    if a == ['--selftest']:
        return selftest()
    if a and a[0] == '--known':
        accepted = [k for l in open(a[1], encoding='utf-8') if (k := l.split('#')[0].strip())]
        a = a[2:]
    if a and a[0] == '--each':
        a = sorted(d for top in a[1:] for d in glob.glob(os.path.join(top, '*', '*')) if os.path.isdir(d))
    bad = total = 0
    for d in a:
        files = [f for e in ('c', 'cpp', 'h', 'hpp') for f in glob.glob(os.path.join(d, '**', '*.' + e), recursive=True)]
        files = [f for f in files if f'{os.sep}test{os.sep}' not in f]
        problems, n = check({f: open(f, encoding='utf-8', errors='replace').read() for f in files})
        total += n
        for p in problems:
            if any(k in p for k in accepted):
                print('known:', p)
                continue
            bad += 1
            print(('::error::' if os.environ.get('CI') else 'ERROR ') + f'{d}: {p}')
    print(f'{len(a)} drivers, {total} callbacks followed, {bad} problems')
    if not total:
        sys.exit('no callback found: the check does not see anything')
    sys.exit(bool(bad))


if __name__ == '__main__':
    main()
