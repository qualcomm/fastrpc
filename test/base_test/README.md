# FastRPC `base_test`

`base_test` is a device-side AArch64 test runner for FastRPC. It calls the
QAIC-generated interface from the CPU and exercises the corresponding test
skeleton on a Hexagon DSP; it is not a host-side emulator.

## Prerequisites

- A supported AArch64 Linux or Android cross-toolchain.
- CMake 3.21 or newer and Ninja (for the standalone CMake build).
- QAIC, available as an executable file (`QAIC_EXECUTABLE` or `qaic` on `PATH`).
- A host AArch64 cross-toolchain selected with the standard `CC`, `CXX`, `AS`,
  `LD`, `AR`, `RANLIB`, and `STRIP` variables.
- A Hexagon compiler and linker for the DSP skeleton (`HEXAGON_CLANG` and
  `HEXAGON_LD`, or `hexagon-clang` and `ld.lld` on `PATH`). A host GCC does not
  replace the Hexagon compiler for the DSP-side library.
- A device with FastRPC drivers, a running DSP, and access to `/dev/fastrpc-*`.
- The Unity submodule:

  From the workspace root:

  ```sh
  git submodule update --init --recursive
  ```

Linux Autotools builds also require `libyaml` and `libbsd`. Android builds
require an Android NDK and `ANDROID_NDK_HOME`.

Cross-compilation uses the standard CMake toolchain-file mechanism. The
Linux toolchain file reuses the cross-tool variables from the root build when
they are set; the Android NDK toolchain selects its own tools based on the
configured ABI and API level.

For Android, set the NDK location:

```sh
export ANDROID_NDK_HOME=/path/to/android-ndk
```

Set the DSP-only tools explicitly when they are not on `PATH`:

```sh
export QAIC_EXECUTABLE=/path/to/qaic
export HEXAGON_CLANG=/path/to/hexagon-clang
export HEXAGON_LD=/path/to/ld.lld
# export DSP_ARCH=73  # optional; CMake defaults to 73, --enable-base-test to 68
```

Explicit `-D...` CMake values and `--with-qaic`/`--with-dsp-arch` Autotools
options take precedence over environment variables. `CMAKE_C_COMPILER`,
`CMAKE_CXX_COMPILER`, `CMAKE_AR`, `CMAKE_RANLIB`, `CMAKE_LINKER`, and
`CMAKE_STRIP` may be supplied explicitly when a CMake cache value is preferred.
Warnings are enabled with `-Wall -Wextra` but are not errors by default. Pass
`-DBASE_TEST_WERROR=ON` to a CMake configure command to make warnings fatal for
the CPU test targets and Hexagon DSP objects; omit it (or set it to `OFF`) to
keep warnings non-fatal.

## Build for Linux

### Option 1: `./gitcompile`

From the repository root:

```sh
./gitcompile --host=aarch64-linux-gnu \
  --enable-base-test
```

This builds FastRPC and the legacy `fastrpc_test` runner, then invokes the
base-test CMake build with `-DBASE_TEST_PLUGIN=ON`. Instead of the
`fastrpc-base-test` executable it produces the `libbase_test.so` plugin for
`fastrpc_test` plus the DSP skeleton:

```text
test/base_test/builddir/bin/libbase_test.so
test/base_test/builddir/bin/libfastrpc_base_test_skel.so
```

The skeleton is built for `--with-dsp-arch` (default `68`, so it loads on both
v68 and v75 DSPs). Run `make base-test` separately when `GITCOMPILE_NO_MAKE=1`
was used. `make install` adds them next to the other `fastrpc_test` examples:

```text
$(libdir)/fastrpc_test/libbase_test.so
$(datadir)/fastrpc_test/v68/libfastrpc_base_test_skel.so
$(datadir)/fastrpc_test/v75/libfastrpc_base_test_skel.so
```

`fastrpc_test` loads every library in `$(libdir)/fastrpc_test/`, so the base
tests run as one more example and report `[PASS]`/`[FAIL]`
`libbase_test.so`. The plugin runs all categories on the domain and PD type
given by `-d`/`-U`; tag filters are only available in the executable. To build
the standalone `fastrpc-base-test` executable, use Option 2.

### Option 2: CMake

Build the FastRPC library first, then configure and build the test suite:

```sh
./gitcompile --host=aarch64-linux-gnu

cmake -S test/base_test -B test/base_test/builddir -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$PWD/test/base_test/cmake/toolchain/aarch64-linux-gnu.cmake"
cmake --build test/base_test/builddir
```

To build against an installed FastRPC rather than the in-tree build, pass its
installation prefix to CMake:

```sh
cmake -S test/base_test -B test/base_test/builddir -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$PWD/test/base_test/cmake/toolchain/aarch64-linux-gnu.cmake" \
  -DFASTRPC_PREFIX=/path/to/fastrpc-prefix
cmake --build test/base_test/builddir
```

The prefix must contain the public headers under `include/fastrpc/` and
`libcdsprpc` under `lib/` (or a platform-specific library directory).

## Build for Android

Set `ANDROID_NDK_HOME` as shown above before using either option.

### Option 1: `./gitcompile`

```sh
./gitcompile --host=aarch64-linux-android \
  --enable-base-test
```

### Option 2: CMake

Build the FastRPC library first, then configure and build the Android test
suite with the same Android API level used for the library and supported by the
target device and NDK. `android-35` below is an example; replace it if the
FastRPC library was built for a different API level:

```sh
./gitcompile --host=aarch64-linux-android

cmake -S test/base_test -B test/base_test/builddir -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-35
cmake --build test/base_test/builddir
```

## Expected artifacts

After a successful CMake build (Option 2):

```text
test/base_test/builddir/bin/fastrpc-base-test
test/base_test/builddir/bin/libfastrpc_base_test_skel.so
```

`fastrpc-base-test` is the AArch64 CPU-side runner. `libfastrpc_base_test_skel.so` is
the Hexagon DSP-side skeleton. QAIC-generated sources are placed under
`test/base_test/builddir/idl/generated/`. Pass `-DBASE_TEST_PLUGIN=ON` to build
`libbase_test.so` (the `fastrpc_test` plugin) instead of the executable.

## Deployment

The following example stages both artifacts in the shell-accessible temporary
directory on an Android device:

```sh
adb push test/base_test/builddir/bin/fastrpc-base-test /data/local/tmp/
adb push test/base_test/builddir/bin/libfastrpc_base_test_skel.so /data/local/tmp/
```

The FastRPC DSP loader must support the directory used for the skeleton; do
not assume `/data/local/tmp` is in the device's search path. If it is not, push
the skeleton to a supported DSP library directory and use that path below. If
the skeleton is already installed in a search directory, the second push is
unnecessary; installing `libcdsprpc.so` does not replace the DSP skeleton. The
runner, FastRPC library, skeleton, DSP architecture, and target domain must
come from compatible builds.

No device deployment or execution has been verified for these examples.

## Running the test

Run from the repository root, or adjust the paths accordingly:

```sh
adb shell 'DSP_LIBRARY_PATH=/data/local/tmp /data/local/tmp/fastrpc-base-test -d 3'
```

Use `-d` to select a domain. Without `-d`, the runner runs on all available DSP nodes.
Each domain's tests are printed in their own `BEGIN DOMAIN`/`END DOMAIN` block, and
the per-domain summaries are collected at the end, just above the overall summary.

### Sample output

```text
BEGIN DOMAIN
Name: cdsp
ID: 3

  TEST CalculatorE2E.SumAndMaximum
    Result: PASS

  TEST CalculatorE2E.EmptyInputsAreRejected
    Result: PASS

  TEST HapExampleE2E.FarfRuntimeLoggingCanBeConfigured
    Result: PASS

END DOMAIN
============================================================

DOMAIN SUMMARY
Name: cdsp
ID: 3
Tests: 3
Passed: 3
Failed: 0
Skipped: 0
Result: PASS

============================================================

OVERALL SUMMARY
Tests: 3
Passed: 3
Failed: 0
Skipped: 0
Result: PASS
```

## Test suites

`fastrpc-base-test` runs three categories, in this order:

| Category | Directory | Suites |
|---|---|---|
| `unit` | `test/unit/` | `dspqueue`: 111 cases over the CPU-side `dspqueue_*` API (create, close, export, read, write, peek, get-stat). |
| `feature` | `test/feature/` | `dspqueue`: 6 cases covering echo, data-processing, and buffer-management flows against the DSP skel. |
| `e2e` | `test/e2e/` | Calculator and HAP example flows. |

Each category is registered with `base_test_add_category()` in its
`CMakeLists.txt`. Every direct child directory with an `all_tests.c` is a
suite, and that file must define `run_<suite>_<category>_tests()`. Each
dispatched test case needs `TEST_CASE_METADATA`, and per-test FastRPC setup
belongs in `TEST_SETUP` (call `test_utils_setup_test()`).

The dspqueue feature suite drives three IDL methods in
`idl/fastrpc_base_test.idl`, implemented in
`idl/impl/fastrpc_base_test_imp.c`:

- `dspqueue_start(dsp_queue_id)`: imports the CPU-created queue on the DSP
  and registers the echo and byte-square packet handler.
- `dspqueue_write_resp(message)`: writes a message from the DSP back to the
  CPU.
- `dspqueue_stop(process_time)`: closes the DSP-side queue and returns the
  number of bytes processed by byte-square packets.

Unit cases are tagged `unit`, and feature cases are tagged `feature`. Both
are also tagged `DspQueue` and `positive` or `negative`, so you can select
them with `--any-tags` or `--all-tags`.

DspQueue is only available on CDSP cores, so every dspqueue case also carries
`TEST_METADATA_CORES(TEST_CORE_CDSP)`. On other domains (ADSP, SDSP, GDSP, ...)
these cases are reported as `SKIP` with `Reason: test requires a CDSP core`.

### Restricting a test to a DSP core

`TEST_CASE_METADATA` accepts `TEST_METADATA_CORES(...)` alongside
`TEST_METADATA_TAGS(...)` and `TEST_METADATA_DOMAINS(...)`. Cores are the
`test_dsp_core_t` values from `utils/fastrpc_utils/test_domain.h`
(`TEST_CORE_ADSP`, `TEST_CORE_MDSP`, `TEST_CORE_SDSP`, `TEST_CORE_CDSP`,
`TEST_CORE_GDSP`); `test_domain_core_for()` maps a domain ID to its core, so
`TEST_CORE_CDSP` matches both `cdsp` and `cdsp1`. If both domains and cores are
given, a domain must match both lists.

```c
TEST_CASE_METADATA(DspQueueCreate, ValidDefaultParametersSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_create")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));
```

## CLI reference

```text
fastrpc-base-test [options]
```

| Option | Description |
|---|---|
| `-d DOMAIN` | Select a DSP domain; repeat to select multiple domains. |
| `-u 0\|1` | Disable or enable unsigned-PD control (default: `1`). |
| `-l tests\|groups\|tags` | List tests, groups, or tags and exit. |
| `--list-tests` | List test cases and exit. |
| `--list-groups` | List test groups and exit. |
| `--list-tags` | List registered tags and exit. |
| `--any-tags TAG` | Select a test matching at least one supplied tag; repeatable. |
| `--all-tags TAG` | Select a test matching every supplied tag; repeatable. |
| `-g GROUP` / `-G TEXT` | Select an exact group, or groups containing `TEXT`. |
| `-n CASE` / `-N TEXT` | Select an exact case, or cases containing `TEXT`. |
| `-r COUNT` | Repeat selected tests `COUNT` times. |
| `-v` | Show passing-test output. |
| `-s`, `--silent` | Hide passing-test output. |
| `-h`, `--help` | Print help and exit. |

Examples:

```sh
# Run CDSP.
./test/base_test/builddir/bin/fastrpc-base-test -d 3

# Run only the named case twice.
./test/base_test/builddir/bin/fastrpc-base-test \
  -d 3 -g CalculatorE2E -n SumAndMaximum -r 2

# Run only the dspqueue feature cases.
./test/base_test/builddir/bin/fastrpc-base-test -d 3 --all-tags DspQueue --all-tags feature

# Inspect test metadata without opening a DSP session.
./test/base_test/builddir/bin/fastrpc-base-test --list-tests
```
