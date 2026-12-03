# Migrating from fastrpc_test to fastrpc-base-test

`fastrpc-base-test` is replacing the legacy `fastrpc_test` runner in
`test/`. Unlike `fastrpc_test`, which ships prebuilt stub libraries and DSP
skeletons, `fastrpc-base-test` generates its stub and skeleton from
`idl/fastrpc_base_test.idl` and builds them from source, and reports
per-case results. The two runners coexist during the migration.

## Coverage and options

| `fastrpc_test` | `fastrpc-base-test` |
|---|---|
| `calculator` example | `CalculatorE2E` suite |
| `hap_example` example | `HapExampleE2E` suite |
| `multithreading` example | Not ported yet |
| — | DSPQueue unit and feature suites |
| `-d DOMAIN`, one domain (default CDSP) | `-d DOMAIN`, repeatable; default is every running domain |
| `-U 0\|1` | `-u 0\|1` |
| `-t linux\|android` | Not needed: the runner is built for one target |
| `-a v68\|v75`, prebuilt skeletons | DSP architecture fixed at build time (`--with-dsp-arch`) |
| Installed by `make install` | Not installed; run from `test/base_test/builddir/bin/` |
| One pass/fail line per example | Per-case results, tag/group/case selection, `--list-tests` |

## Plan

1. **Bring up py_qaic upstream.** `fastrpc-base-test` needs a QAIC compiler
   to generate its stub and skeleton. Once the open-source py_qaic is
   available upstream, the suite can be built without the Hexagon SDK.
2. **Package in meta-qcom.** With py_qaic available, package
   `fastrpc-base-test` and its skeleton as part of meta-qcom so the suite
   is built and installed with the rest of the image.
3. **Keep the legacy binaries.** There is no open-source tool to sign DSP
   skeletons, so a skeleton built from source can only run in an unsigned
   PD. `fastrpc_test` and its prebuilt, signed `linux/`, `android/`,
   `v68/` and `v75/` artifacts stay in the tree until an open-source
   signing alternative exists.
