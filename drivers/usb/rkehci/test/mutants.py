#!/usr/bin/env python3
"""mutants.py - can the host test fail? Break the core in one place at a
time, in ways that would lose data or crash a board, and require that the
test notices each one. Run by make mutants.

SPDX-License-Identifier: GPL-2.0-only
"""
import os, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
CORE = [os.path.join(HERE, '..', n) for n in ('ehci_core.c', 'ehci_iso.c')]
FLAGS = ['-std=gnu11', '-O2', '-w', '-I', HERE]

# what breaks, the code, what it becomes
MUTANTS = [
    ('async queue head reused without the doorbell',
     '        P->Qh = QhWaitDoorbell;\n    }\n    if (!C->Running)', '        P->Qh = QhWaitDoorbell;\n    }\n    if (P->Type != EHCI_TYPE_INTERRUPT || !C->Running)'),
    ('periodic queue head reused at once', '& 0x3FFF) >= 16)', '& 0x3FFF) >= 0)'),
    ('qTD started before it is written',
     '    TdWr(C, Pipe, Td, EHCI_TD_NEXT, Next);\n    TdWr(C, Pipe, Td, EHCI_TD_ALT, Alt);\n    TdWr(C, Pipe, Td, EHCI_TD_BUF(0), Pa);',
     '    TdWr(C, Pipe, Td, EHCI_TD_TOKEN, Token | EHCI_TOK_ACTIVE | EHCI_TOK_CERR_3);\n    TdWr(C, Pipe, Td, EHCI_TD_NEXT, Next);\n    TdWr(C, Pipe, Td, EHCI_TD_ALT, Alt);\n    TdWr(C, Pipe, Td, EHCI_TD_BUF(0), Pa);'),
    ('a short packet does not end the queue', 'WriteTd(C, pipe, td, next, end,', 'WriteTd(C, pipe, td, next, EHCI_T,'),
    ('a stall after a retry is a transaction error', 'if (EHCI_TOK_CERR(Token) &&', 'if (!(Token & EHCI_TOK_XACT) &&'),
    ('the toggle is not cleared after a stall', '        token &= ~EHCI_TOK_DT;\n', ''),
    ('a cancelled read loses its data', '                (void)RetireFlight(C, P, token);\n            }\n            break;', '            }\n            break;'),
    ('split transactions late in the frame', '        uframes = 4;', '        uframes = 8;'),
    ('pieces that are not whole packets', 'EHCI_SLOT_BYTES / P->MaxPacket * P->MaxPacket', 'EHCI_SLOT_BYTES'),
    ('reset after a short packet leaves the old Next', '    QhWr(C, Pipe, EHCI_QH_NEXT, TdPa(C, Pipe, FirstTd(P)));\n    EhciOsBarrier();\n    QhWr(C, Pipe, EHCI_QH_TOKEN, token);',
     '    QhWr(C, Pipe, EHCI_QH_TOKEN, token);'),
    ('no hand-over to the companion', 'PortBits(Ps, EHCI_PORT_OWNER, 0)', 'PortBits(Ps, 0, 0)'),
    ('periodic bandwidth is not checked', 'if (peak > UFRAME_LIMIT)', 'if (0)'),
    ('periodic bandwidth is not given back', '    AddLoad(C, P, 0);\n', ''),
    ('a lost doorbell hangs', '            answered = 1;\n', ''),
    ('the port reset is never ended', "        OpWr(C, EHCI_PORTSC(Port), PortBits(ps, 0, EHCI_PORT_PR));\n        q->Op = PortResetSettle;", '        q->Op = PortResetSettle;'),
    ('registers read after they are gone', '        if (C->Running)     /* stopped', '        if (1)     /* stopped'),
    ('sleep forgets the ports it suspended', 'C->Ports[n].SuspendedByUs = 1;', ';'),
    ('iso: a frame is started after the controller fetched it', '#define LEAD            2', '#define LEAD            1'),
    ('iso: a missed packet is waited for', 'if (!passed && (rec->Req ?', 'if ((rec->Req ?'),
    ('iso: a missed packet counts as good', '            if (t & EHCI_ITD_ACTIVE)\n                result = EhciNotAccessed;\n            else if', '            if'),
    ('iso: a late packet counts as good', 'R->Filled++, EhciLate, 0', 'R->Filled++, EhciOk, 0'),
    ('iso: a packet starts in the wrong page', '(page >> 12) << 12 |', '0 |'),
    ('iso: start splits without their position', '(parts > 1 ? EHCI_SITD_TP_BEGIN : 0) | parts', 'parts'),
    ('iso: a cancelled frame runs all the same', '            ClearFrame(C, I, rec->Frame % EHCI_ISO_FRAMES);\n    }', '            ;\n    }'),
    ('iso: the translator is given more than its bus carries', 'if (busy[bit] + n > 188)', 'if (0)'),
    ('iso: nobody comes back to a stream that was reconfigured', 'waiting |= I->First != 0;', ';'),
    ('iso: an siTD linked as an iTD', '? 0 : EHCI_LINK_SITD', '? 0 : 0'),
    ('descriptors rewritten one micro-frame after they were unlinked', '>= 16)\n            QhReleased', '>= 1)\n            QhReleased'),
    ('iso: a stream forgets its bandwidth', 'if (P->Type == EHCI_TYPE_ISO && P->Node == EHCI_NONE && !PlaceIso(C, P))\n        return 0;',
     'if (P->Type == EHCI_TYPE_ISO && !PlaceIso(C, P))\n        return 0;'),
]


def main():
    good = ''
    for n in CORE:
        with open(n, encoding='ascii') as f:
            good += f.read()
    missed = 0
    with tempfile.TemporaryDirectory() as top:
        exe, src = os.path.join(top, 't'), [os.path.join(top, os.path.basename(n)) for n in CORE]
        for name, old, new in [('(unchanged)', '', '')] + MUTANTS:
            if old and good.count(old) != 1:
                sys.exit(f'{name}: found {good.count(old)} times in the core, want once')
            for n, to in zip(CORE, src):
                with open(n, encoding='ascii') as f:
                    text = f.read()
                with open(to, 'w', encoding='ascii') as f:
                    f.write((text.replace(old, new) if old else text).replace('#include "ehci_core.h"', '#include "../ehci_core.h"'))
            subprocess.run([os.environ.get('CC', 'gcc'), *FLAGS, '-o', exe, os.path.join(HERE, 'test.c'),
                            os.path.join(HERE, 'sim.c'), *src], check=True)
            try:
                r = subprocess.run([exe], capture_output=True, text=True, timeout=120)
                caught, how = r.returncode != 0, (r.stderr.strip().splitlines() or ['exit %d' % r.returncode])[-1]
            except subprocess.TimeoutExpired:
                caught, how = True, 'no end after 120 s'
            if caught == (not old):
                missed += 1
                print(f'MISSED  {name}' if old else f'FAILED  {name}: {how}')
            else:
                print(f'caught  {name}: {os.path.basename(how) if old else ""}' if old else 'ok      (unchanged)')
    sys.exit(1 if missed else 0)


if __name__ == '__main__':
    main()
