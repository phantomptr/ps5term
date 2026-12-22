# SPDX-License-Identifier: GPL-3.0-or-later
"""The shared ELF launcher must pick its breakpoints by firmware (no console access)."""
import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]

HARNESS = r'''
#include <stdint.h>
#include <stdio.h>
#include <sys/types.h>
#define pid_t int
#define PAGE_SIZE 0x4000
enum { PROT_READ = 1, PROT_WRITE = 2, PROT_EXEC = 4, SIGTRAP = 5, SIGCONT = 19 };
#define WIFSTOPPED(s) (((s) & 0xff) == 0x7f)
#define WSTOPSIG(s) ((s) >> 8)
static uint32_t firmware;
static int stop_status, injected, stopped_at;
static uint8_t text[64];
static uint32_t kernel_get_fw_version(void) { return firmware; }
static intptr_t kernel_dynlib_entry_addr(pid_t pid, uint32_t handle)
{ (void)pid; return handle == 1 ? 0x1000 : 0; }
static int kernel_mprotect(pid_t pid, intptr_t addr, size_t size, int prot)
{ (void)pid; (void)addr; (void)size; return prot == 7 ? 0 : -1; }
static int pt_copyout(pid_t pid, intptr_t addr, void *out, size_t size)
{ (void)pid; (void)size; *(uint8_t *)out = text[addr - 0x1000]; return 0; }
static int pt_copyin(pid_t pid, const void *in, intptr_t addr, size_t size)
{ (void)pid; (void)size; text[addr - 0x1000] = *(const uint8_t *)in; return 0; }
static long pt_syscall(pid_t pid, int number, ...) { (void)pid; injected = number; return 0; }
static int pt_continue(pid_t pid, int sig)
{
    (void)pid; (void)sig;
    for (int i = 0; i < 64; ++i) if (text[i] == 0xcc) stopped_at = i;
    return 0;
}
static int waitpid(pid_t pid, int *status, int options)
{ (void)options; *status = stop_status; return pid; }
@FUNCTIONS@
int main(void)
{
    const uint32_t versions[] = {0x13600000, 0x14000000, 0x14220000};
    for (int i = 0; i < 4; ++i) {
        firmware = versions[i < 3 ? i : 1];
        stop_status = i < 3 ? 0x057f : 0x0b7f; /* last: SIGSEGV instead of SIGTRAP */
        injected = 0; stopped_at = -1;
        for (int j = 0; j < 64; ++j) text[j] = 0x90;
        int result = elfldr_relocate(1);
        printf("%d %d %d %d %x\n", result, injected, stopped_at,
               (int)elfldr_main_offset(), (unsigned)text[15]);
    }
}
'''


class ElfldrFirmwareTests(unittest.TestCase):
    def test_launch_breakpoints_follow_the_firmware(self):
        source = (ROOT / 'third_party/shsrv/elfldr.c').read_text(encoding='utf-8')
        functions = []
        for name in ('elfldr_break_at', 'elfldr_relocate', 'elfldr_main_offset'):
            match = re.search(rf'^static \w+\n{name}\(.*?^}}\n', source, re.M | re.S)
            self.assertIsNotNone(match, name)
            functions.append(match.group())
        with tempfile.TemporaryDirectory() as temporary:
            harness = Path(temporary) / 'elfldr_firmware.c'
            harness.write_text(HARNESS.replace('@FUNCTIONS@', '\n'.join(functions)))
            program = Path(temporary) / 'elfldr_firmware.exe'
            subprocess.run([os.environ.get('HOST_CC', 'clang'), '-std=c11', '-Wall', '-Wextra',
                            '-Werror', str(harness), '-o', str(program)], check=True)
            output = subprocess.run([str(program)], check=True, capture_output=True,
                                    text=True).stdout.splitlines()
        self.assertEqual(output[0], '0 599 -1 58 90')  # 13.60: inject the syscall
        self.assertEqual(output[1], '0 0 15 63 90')    # 14.00: stop after libkernel's own call
        self.assertEqual(output[2], '0 0 15 63 90')    # 14.22
        self.assertEqual(output[3].split()[0], '-1')   # any other stop is a failure
        # The spawn path must use both helpers.
        spawn = source[source.index('\nelfldr_spawn('):]
        self.assertIn('elfldr_relocate(pid)', spawn)
        self.assertIn('brkpoint += elfldr_main_offset();', spawn)


if __name__ == '__main__':
    unittest.main()
