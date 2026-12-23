SUBDIRS = inc idl src test files Docs/manpages

ACLOCAL_AMFLAGS = -I m4

COVERAGE_INFO = fastrpc-coverage.info
COVERAGE_REPORT_DIR = fastrpc-coverage

if CODE_COVERAGE_ENABLED
coverage: all
	$(LCOV) --capture --initial \
		--directory "$(abs_top_builddir)/src" \
		--base-directory "$(abs_top_srcdir)/src" \
		--gcov-tool "$(GCOV)" \
		--output-file "$(COVERAGE_INFO).base"
	$(LCOV) --capture \
		--directory "$(abs_top_builddir)/src" \
		--base-directory "$(abs_top_srcdir)/src" \
		--gcov-tool "$(GCOV)" \
		--output-file "$(COVERAGE_INFO).run"
	$(LCOV) --add-tracefile "$(COVERAGE_INFO).base" \
		--add-tracefile "$(COVERAGE_INFO).run" \
		--output-file "$(COVERAGE_INFO).tmp"
	$(LCOV) --extract "$(COVERAGE_INFO).tmp" '*/src/*' \
		--output-file "$(COVERAGE_INFO)"
	$(GENHTML) "$(COVERAGE_INFO)" \
		--output-directory "$(COVERAGE_REPORT_DIR)" \
		--title "FastRPC code coverage" \
		--legend --show-details
	$(RM) "$(COVERAGE_INFO).base" "$(COVERAGE_INFO).run" \
		"$(COVERAGE_INFO).tmp"
	@echo "Coverage report: $(abs_top_builddir)/$(COVERAGE_REPORT_DIR)/index.html"
else
coverage:
	@echo "Reconfigure with --enable-code-coverage to generate a coverage report."
	@false
endif

coverage-clean:
	-find "$(abs_top_builddir)" -name '*.gcda' -delete
	$(RM) "$(COVERAGE_INFO)" "$(COVERAGE_INFO).base" \
		"$(COVERAGE_INFO).run" "$(COVERAGE_INFO).tmp"
	$(RM) -r "$(COVERAGE_REPORT_DIR)"

clean-local: coverage-clean $(BASE_TEST_CLEAN_TARGET)

.PHONY: coverage coverage-clean base-test base-test-stage base-test-clean src/libcdsprpc.la

BASE_TEST_SRCDIR = $(abs_top_srcdir)/test/base_test
BASE_TEST_BUILDDIR = $(abs_top_builddir)/test/base_test/builddir
BASE_TEST_STAGEDIR = $(BASE_TEST_BUILDDIR)/_stage
BASE_TEST_CMAKE = @CMAKE@
BASE_TEST_QAIC = @QAIC_EXECUTABLE@
BASE_TEST_HEXAGON_CLANG = @HEXAGON_CLANG@
BASE_TEST_HEXAGON_LD = @HEXAGON_LD@
BASE_TEST_DSP_ARCH = @BASE_TEST_DSP_ARCH@
BASE_TEST_TOOLCHAIN_FILE = @BASE_TEST_TOOLCHAIN_FILE@
BASE_TEST_CMAKE_EXTRA_ARGS = @BASE_TEST_CMAKE_EXTRA_ARGS@

# Ship test/base_test (including the vendor/unity submodule contents, when
# checked out) via a dist-hook instead of a $(shell find ...) EXTRA_DIST
# assignment.  The recipe runs under $(SHELL), avoiding GNU make's parse-time
# $(shell ...) extension.
dist-hook:
	@basetestdir=`cd '$(distdir)' && pwd`/test/base_test; \
	cd '$(BASE_TEST_SRCDIR)' && \
	find . -type f ! -path './builddir/*' ! -name '.git' | \
	while read -r f; do \
		$(MKDIR_P) "$$basetestdir/$$(dirname "$$f")"; \
		cp -p "$$f" "$$basetestdir/$$f"; \
	done

if BASE_TEST_ENABLED

all-local: base-test

base-test: base-test-stage
	$(MKDIR_P) "$(BASE_TEST_BUILDDIR)"
	"$(BASE_TEST_CMAKE)" -S "$(BASE_TEST_SRCDIR)" \
		-B "$(BASE_TEST_BUILDDIR)" \
		-DCMAKE_TOOLCHAIN_FILE="$(BASE_TEST_TOOLCHAIN_FILE)" \
		$(BASE_TEST_CMAKE_EXTRA_ARGS) \
		-DFASTRPC_PREFIX="$(BASE_TEST_STAGEDIR)" \
		-UFASTRPC_LIBRARY -UFASTRPC_ROOT -UFASTRPC_INCLUDE_DIR \
		-DQAIC_EXECUTABLE="$(BASE_TEST_QAIC)" \
		-DHEXAGON_CLANG="$(BASE_TEST_HEXAGON_CLANG)" \
		-DHEXAGON_LD="$(BASE_TEST_HEXAGON_LD)" \
		-DDSP_ARCH="$(BASE_TEST_DSP_ARCH)" \
		-DBASE_TEST_PLUGIN=ON \
		-DCMAKE_SKIP_BUILD_RPATH=ON \
		-DCMAKE_C_COMPILER="$(CC)" \
		-DCMAKE_CXX_COMPILER="$(CXX)" \
		-DCMAKE_AR="$(AR)" \
		-DCMAKE_RANLIB="$(RANLIB)" \
		-DCMAKE_LINKER="$(LD)" \
		-DCMAKE_STRIP="$(STRIP)" \
		-DCMAKE_C_FLAGS="$(CPPFLAGS) $(CFLAGS)" \
		-DCMAKE_CXX_FLAGS="$(CPPFLAGS) $(CXXFLAGS)" \
		-DCMAKE_EXE_LINKER_FLAGS="$(LDFLAGS)"
	"$(BASE_TEST_CMAKE)" --build "$(BASE_TEST_BUILDDIR)"

# `make install DESTDIR=...` rebuilds through all-local; clear DESTDIR so the
# private staging install never lands in the packaging root.
base-test-stage: src/libcdsprpc.la
	$(MKDIR_P) "$(BASE_TEST_STAGEDIR)"
	+$(MAKE) -C "$(abs_top_builddir)/inc" install-fastrpc_includeHEADERS \
		DESTDIR= prefix="$(BASE_TEST_STAGEDIR)" exec_prefix="$(BASE_TEST_STAGEDIR)" \
		includedir="$(BASE_TEST_STAGEDIR)/include"
	+$(MAKE) -C "$(abs_top_builddir)/src" install-libLTLIBRARIES \
		lib_LTLIBRARIES=libcdsprpc.la DESTDIR= \
		prefix="$(BASE_TEST_STAGEDIR)" exec_prefix="$(BASE_TEST_STAGEDIR)" \
		libdir="$(BASE_TEST_STAGEDIR)/lib"

# Recursive Automake builds do not expose individual subdirectory targets at
# the top level.  Delegate the library dependency to src/ explicitly so a
# direct or parallel `make base-test` cannot race CMake configuration.
src/libcdsprpc.la:
	+$(MAKE) -C "$(abs_top_builddir)/src" libcdsprpc.la

base-test-clean:
	$(AM_V_at)$(RM) -r "$(BASE_TEST_BUILDDIR)"

BASE_TEST_CLEAN_TARGET = base-test-clean
distclean-local: base-test-clean

# Install the plugin next to the prebuilt test/fastrpc_test modules so the
# legacy runner loads it, and the skel into every DSP directory that
# fastrpc_test -a selects and that can execute the built architecture.
BASE_TEST_TESTLIBDIR = $(libdir)/fastrpc_test
BASE_TEST_TESTDSPDIR = $(datadir)/fastrpc_test
BASE_TEST_PLUGIN_LIB = libbase_test.so
BASE_TEST_SKEL_LIB = libfastrpc_base_test_skel.so
BASE_TEST_DSPS = 68 75

install-exec-local:
	$(MKDIR_P) "$(DESTDIR)$(BASE_TEST_TESTLIBDIR)"
	$(INSTALL_PROGRAM) "$(BASE_TEST_BUILDDIR)/bin/$(BASE_TEST_PLUGIN_LIB)" \
		"$(DESTDIR)$(BASE_TEST_TESTLIBDIR)/$(BASE_TEST_PLUGIN_LIB)"

install-data-local:
	@installed=; \
	for dsp in $(BASE_TEST_DSPS); do \
		test "$$dsp" -ge "$(BASE_TEST_DSP_ARCH)" || continue; \
		echo " $(MKDIR_P) '$(DESTDIR)$(BASE_TEST_TESTDSPDIR)/v$$dsp'"; \
		$(MKDIR_P) "$(DESTDIR)$(BASE_TEST_TESTDSPDIR)/v$$dsp" || exit 1; \
		echo " $(INSTALL_DATA) $(BASE_TEST_SKEL_LIB) '$(DESTDIR)$(BASE_TEST_TESTDSPDIR)/v$$dsp'"; \
		$(INSTALL_DATA) "$(BASE_TEST_BUILDDIR)/bin/$(BASE_TEST_SKEL_LIB)" \
			"$(DESTDIR)$(BASE_TEST_TESTDSPDIR)/v$$dsp/$(BASE_TEST_SKEL_LIB)" || exit 1; \
		installed=yes; \
	done; \
	test -n "$$installed" || { \
		echo "base-test: no fastrpc_test DSP directory ($(BASE_TEST_DSPS)) can run v$(BASE_TEST_DSP_ARCH); use --with-dsp-arch=68" >&2; \
		exit 1; }

uninstall-local:
	$(RM) "$(DESTDIR)$(BASE_TEST_TESTLIBDIR)/$(BASE_TEST_PLUGIN_LIB)"
	for dsp in $(BASE_TEST_DSPS); do \
		$(RM) "$(DESTDIR)$(BASE_TEST_TESTDSPDIR)/v$$dsp/$(BASE_TEST_SKEL_LIB)"; \
	done

endif
