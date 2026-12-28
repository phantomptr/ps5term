# sdk-crt

The startup code (`crt/`) of [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk), GPL-3.0
(see `LICENSE`). `tools/build-sdk-crt.sh` builds it, and it is linked into PS5Term's PS5 programs
in place of the `crt1.o` of SDK v0.50.

Why: v0.50 knows firmware up to 14.22. On a firmware it does not know, a program ends before its
`main()`, so `run`, `lx`, `games` and `launch` did nothing on 14.23, 14.40 and 14.42.

Taken from PS5Upload's copy: the SDK's development version of 2026-12-23 (dfcd88c5), with these
changes:

- a kernel search that finds nothing does not stop the program (`kernel.c`, `kernel_iommu.c`,
  `kernel_procio.c`), and one of them runs on first use only;
- one kernel read or write at a time (`kernel.c`);
- `mdbg_memop` always puts the credentials back (`mdbg.c`).

When an SDK release knows these versions, compare it with this copy and drop what it covers.
