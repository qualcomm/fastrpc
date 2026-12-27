lib_LTLIBRARIES =

LIBDSPRPC_CFLAGS = -fno-short-enums -U_DEBUG -DARM_ARCH_7A -DLE_ENABLE -DENABLE_UPSTREAM_DRIVER_INTERFACE -DUSE_SYSLOG -DCONFIG_BASE_DIR='"$(CONFIG_BASE_DIR)"' -DMACHINE_NAME_PATH='"/sys/firmware/devicetree/base/model"' -I$(top_srcdir)/inc @STRICTER_CFLAGS@ @STRICTER_CPPFLAGS@

LIBDSPRPC_LDFLAGS = @STRICTER_LDFLAGS@

if ANDROID_CC
LIBDSPRPC_CFLAGS += -DDEFAULT_DSP_SEARCH_PATHS='";/vendor/lib/rfsa/adsp;/vendor/dsp;"'
else
LIBDSPRPC_CFLAGS += -DPARSE_YAML @YAML_CFLAGS@ @BSD_CFLAGS@ -DDEFAULT_DSP_SEARCH_PATHS='";/usr/lib/rfsa/adsp;/usr/lib/dsp;"'
endif

LIBDSPRPC_SOURCES = \
		fastrpc_domains.c \
		fastrpc_domain_watcher.c \
		fastrpc_domain_discovery_devnode.c \
		fastrpc_apps_user.c \
		fastrpc_perf.c \
		fastrpc_pm.c \
		fastrpc_config.c \
		fastrpc_mem.c \
		fastrpc_notif.c \
		fastrpc_ioctl.c \
		fastrpc_log.c \
		fastrpc_procbuf.c \
		fastrpc_cap.c \
		log_config.c \
		dspsignal.c \
		dspqueue/dspqueue_cpu.c \
		dspqueue/dspqueue_rpc_stub.c \
		listener_android.c \
		apps_std_imp.c \
		apps_mem_imp.c \
		apps_mem_skel.c \
		rpcmem_linux.c \
		adspmsgd.c \
		adspmsgd_printf.c \
		std_path.c \
		std_dtoa.c \
		BufBound.c \
		platform_libs.c \
		pl_list.c \
		gpls.c \
		remotectl_stub.c \
		remotectl1_stub.c \
		adspmsgd_apps_skel.c \
		adspmsgd_adsp_stub.c \
		adspmsgd_adsp1_stub.c \
		apps_remotectl_skel.c \
		adsp_current_process_stub.c \
		adsp_current_process1_stub.c \
		adsp_listener_stub.c \
		adsp_listener1_stub.c \
		apps_std_skel.c \
		adsp_perf_stub.c \
		adsp_perf1_stub.c \
		mod_table.c \
		fastrpc_context.c

if ANDROID_CC
# Do nothing (or Android-specific sources)
else
LIBDSPRPC_SOURCES += fastrpc_config_parser.c
endif

LIBDEFAULT_LISTENER_SOURCES = \
				adsp_default_listener.c \
				adsp_default_listener_stub.c \
				adsp_default_listener1_stub.c

LIBSENSORSPD_LISTENER_SOURCES = $(LIBDEFAULT_LISTENER_SOURCES) \
				sns_paths.c \
				sns_registry_skel.c

if ANDROID_CC
USE_LOG = -llog
libadsprpc_la_LIBADD = -ldl -lm $(USE_LOG)
libcdsprpc_la_LIBADD = -ldl -lm $(USE_LOG)
libsdsprpc_la_LIBADD = -ldl -lm $(USE_LOG)
else
# Add YAML and BSD libs to link flags for non-Android builds
libadsprpc_la_LIBADD = -ldl -lm @YAML_LIBS@ @BSD_LIBS@
libcdsprpc_la_LIBADD = -ldl -lm @YAML_LIBS@ @BSD_LIBS@
libsdsprpc_la_LIBADD = -ldl -lm @YAML_LIBS@ @BSD_LIBS@
endif

ADSP_CFLAGS = $(LIBDSPRPC_CFLAGS) -DDEFAULT_DOMAIN_ID=0

lib_LTLIBRARIES += libadsprpc.la
libadsprpc_la_SOURCES = $(LIBDSPRPC_SOURCES)
libadsprpc_la_LDFLAGS = -version-number @LT_VERSION_NUMBER@ $(LIBDSPRPC_LDFLAGS)
libadsprpc_la_CFLAGS = $(ADSP_CFLAGS)

lib_LTLIBRARIES += libadsp_default_listener.la
libadsp_default_listener_la_SOURCES = $(LIBDEFAULT_LISTENER_SOURCES)
libadsp_default_listener_la_DEPENDENCIES = libadsprpc.la
libadsp_default_listener_la_LDFLAGS = libadsprpc.la -shared -module $(USE_LOG) -version-number @LT_VERSION_NUMBER@ $(LIBDSPRPC_LDFLAGS)
libadsp_default_listener_la_CFLAGS = $(ADSP_CFLAGS) -DUSE_SYSLOG

lib_LTLIBRARIES += libadsp_sensorspd_listener.la
libadsp_sensorspd_listener_la_SOURCES = $(LIBSENSORSPD_LISTENER_SOURCES)
libadsp_sensorspd_listener_la_DEPENDENCIES = libadsprpc.la
libadsp_sensorspd_listener_la_LDFLAGS = libadsprpc.la -shared -module $(USE_LOG) -version-number @LT_VERSION_NUMBER@ $(LIBDSPRPC_LDFLAGS)
libadsp_sensorspd_listener_la_CFLAGS = $(ADSP_CFLAGS) -DUSE_SYSLOG -DSENSORSPD_LISTENER

CDSP_CFLAGS = $(LIBDSPRPC_CFLAGS) -DDEFAULT_DOMAIN_ID=3

lib_LTLIBRARIES += libcdsprpc.la
libcdsprpc_la_SOURCES = $(LIBDSPRPC_SOURCES)
libcdsprpc_la_LDFLAGS = -version-number @LT_VERSION_NUMBER@ $(LIBDSPRPC_LDFLAGS)
libcdsprpc_la_CFLAGS = $(CDSP_CFLAGS)

lib_LTLIBRARIES += libcdsp_default_listener.la
libcdsp_default_listener_la_SOURCES = $(LIBDEFAULT_LISTENER_SOURCES)
libcdsp_default_listener_la_DEPENDENCIES = libcdsprpc.la
libcdsp_default_listener_la_LDFLAGS = libcdsprpc.la -shared -module $(USE_LOG) -version-number @LT_VERSION_NUMBER@ $(LIBDSPRPC_LDFLAGS)
libcdsp_default_listener_la_CFLAGS = $(CDSP_CFLAGS) -DUSE_SYSLOG

SDSP_CFLAGS = $(LIBDSPRPC_CFLAGS) -DDEFAULT_DOMAIN_ID=2

lib_LTLIBRARIES += libsdsprpc.la
libsdsprpc_la_SOURCES = $(LIBDSPRPC_SOURCES)
libsdsprpc_la_LDFLAGS = -version-number @LT_VERSION_NUMBER@ $(LIBDSPRPC_LDFLAGS)
libsdsprpc_la_CFLAGS = $(SDSP_CFLAGS)

lib_LTLIBRARIES += libsdsp_default_listener.la
libsdsp_default_listener_la_SOURCES = $(LIBDEFAULT_LISTENER_SOURCES)
libsdsp_default_listener_la_DEPENDENCIES = libsdsprpc.la
libsdsp_default_listener_la_LDFLAGS = libsdsprpc.la -shared -module $(USE_LOG) -version-number @LT_VERSION_NUMBER@ $(LIBDSPRPC_LDFLAGS)
libsdsp_default_listener_la_CFLAGS = $(SDSP_CFLAGS) -DUSE_SYSLOG

lib_LTLIBRARIES += libsdsp_sensorspd_listener.la
libsdsp_sensorspd_listener_la_SOURCES = $(LIBSENSORSPD_LISTENER_SOURCES)
libsdsp_sensorspd_listener_la_DEPENDENCIES = libsdsprpc.la
libsdsp_sensorspd_listener_la_LDFLAGS = libsdsprpc.la -shared -module $(USE_LOG) -version-number @LT_VERSION_NUMBER@ $(LIBDSPRPC_LDFLAGS)
libsdsp_sensorspd_listener_la_CFLAGS = $(SDSP_CFLAGS) -DUSE_SYSLOG -DSENSORSPD_LISTENER

sbin_PROGRAMS = adsprpcd cdsprpcd sdsprpcd gdsprpcd

adsprpcddir = $(libdir)
adsprpcd_SOURCES = dsprpcd.c
adsprpcd_DEPENDENCIES = libadsp_default_listener.la libadsp_sensorspd_listener.la
adsprpcd_CFLAGS = -I$(top_srcdir)/inc -DDEFAULT_DOMAIN_ID=0 -DUSE_SYSLOG -DUSE_ADSP
adsprpcd_LDADD = -ldl $(USE_LOG)


cdsprpcddir = $(libdir)
cdsprpcd_SOURCES = dsprpcd.c
cdsprpcd_DEPENDENCIES = libcdsp_default_listener.la
cdsprpcd_CFLAGS = -I$(top_srcdir)/inc -DDEFAULT_DOMAIN_ID=3 -DUSE_SYSLOG -DUSE_CDSP
cdsprpcd_LDADD =  -ldl $(USE_LOG)


sdsprpcddir = $(libdir)
sdsprpcd_SOURCES = dsprpcd.c
sdsprpcd_DEPENDENCIES = libsdsp_default_listener.la libsdsp_sensorspd_listener.la
sdsprpcd_CFLAGS = -I$(top_srcdir)/inc -DDEFAULT_DOMAIN_ID=2 -DUSE_SYSLOG -DUSE_SDSP
sdsprpcd_LDADD =  -ldl $(USE_LOG)

# GDSP daemon shares CDSP libraries (not a typo)
gdsprpcddir = $(libdir)
gdsprpcd_SOURCES = dsprpcd.c
gdsprpcd_DEPENDENCIES = libcdsp_default_listener.la
gdsprpcd_CFLAGS = -I$(top_srcdir)/inc -DDEFAULT_DOMAIN_ID=5 -DUSE_SYSLOG -DUSE_GDSP
gdsprpcd_LDADD =  -ldl $(USE_LOG)
