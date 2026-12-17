// Copyright (c) 2024, Qualcomm Innovation Center, Inc. All rights reserved.
// SPDX-License-Identifier: BSD-3-Clause

#ifndef FASTRPC_INTERNAL_H
#define FASTRPC_INTERNAL_H

#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <semaphore.h>

#include "HAP_farf.h"
#include "AEEStdErr.h"
#include "remote64.h"
#include "verify.h"
#include "AEEstd.h"
#include "AEEQList.h"
#include "AEEStdErr.h"
#include "fastrpc_common.h"
#include "fastrpc_ioctl.h"
#include "fastrpc_hash_table.h"

// Aligns the memory
#define ALIGN_B(p, a)	      (((p) + ((a) - 1)) & ~((a) - 1))

/*
 * Domain ID terminology used throughout this file and its callers:
 *
 *   legacy domain id    - identifies a physical DSP instance via the
 *                         original fixed enum that predates dynamic
 *                         discovery, e.g. ADSP_DOMAIN_ID=0, CDSP_DOMAIN_ID=3.
 *                         Range: 0..NUM_DOMAINS-1.
 *
 *   logical domain id   - identifies a physical DSP instance via the
 *                         dynamic-discovery scheme (also called "dynamic
 *                         domain id"). Same role as a legacy domain id --
 *                         just a different numbering, used for instances
 *                         discovered at runtime instead of hardcoded.
 *                         Formula and range: see below.
 *
 *   effective domain id - a physical domain id (legacy OR logical) PLUS
 *                         which session on it, packed into one int. This
 *                         is the value actually used to key session/hlist
 *                         lookups -- a domain id alone is not enough,
 *                         since one physical domain can have multiple
 *                         sessions. Legacy and dynamic effective ids share
 *                         one int namespace and are told apart purely by
 *                         numeric range (IS_DYNAMIC_EFFEC_DOMAIN_ID()).
 *
 *   normalize            - not a distinct id category, but a conversion:
 *                         some callers compute an effective id using the
 *                         legacy formula for a domain that was actually
 *                         discovered dynamically (e.g. "cdsp" -> legacy
 *                         effective id 3, when cdsp is really nsp1000).
 *                         normalize_effec_domain_id() detects that case
 *                         and rewrites it to the real dynamic effective
 *                         id, if that dynamic session exists -- otherwise
 *                         it's left unchanged (falls back to the legacy
 *                         session) for backward compatibility.
 *
 * Dynamic domain system: effective domain ID multiplier.
 * For dynamic domains: effec_id = logical_id * EFFEC_DOMAIN_ID_MULTIPLIER + session
 * For legacy domains:  effec_id = legacy_domain_id + NUM_DOMAINS * session
 *
 * Logical ID formula:
 *   logical_id = (dsp_type * 1000) + instance_id
 *   NSP  type=1: 1000 (nsp1000), 1001 (nsp1001), 1002, 1003
 *   HPASS type=5: 5000 (hpass5000/adsp), 5001 (hpass5001), 5002 (hpass5002)
 */
#define EFFEC_DOMAIN_ID_MULTIPLIER      100
#define FASTRPC_MIN_LOGICAL_DOMAIN_ID   1000
#define FASTRPC_MAX_LOGICAL_DOMAIN_ID   5999

/* True if id is a dynamic logical domain ID (not a legacy 0..NUM_DOMAINS-1 ID) */
#define IS_DYNAMIC_DOMAIN_ID(id) \
    ((id) >= FASTRPC_MIN_LOGICAL_DOMAIN_ID && (id) <= FASTRPC_MAX_LOGICAL_DOMAIN_ID)

/* Compute effective domain ID for a dynamic domain */
#define GET_DYNAMIC_EFFEC_DOMAIN_ID(logical_id, session) \
    ((logical_id) * EFFEC_DOMAIN_ID_MULTIPLIER + (session))

/* True if effec_id belongs to the dynamic domain system */
#define IS_DYNAMIC_EFFEC_DOMAIN_ID(effec_id) \
    IS_DYNAMIC_DOMAIN_ID((effec_id) / EFFEC_DOMAIN_ID_MULTIPLIER)

/* Decode logical domain ID from a dynamic effective domain ID */
#define GET_LOGICAL_FROM_DYNAMIC_EFFEC(effec_id) \
    ((effec_id) / EFFEC_DOMAIN_ID_MULTIPLIER)

/*
 * Domain information shared by all session nodes for one physical domain.
 * Populated from device node probing.
 */
typedef struct {
    fastrpc_domain domain_info;             /* public info returned to clients */
    int            legacy_domain_id;        /* e.g. ADSP_DOMAIN_ID=0, or -1 */
    char           legacy_domain_name[MAX_DOMAIN_NAMELEN]; /* e.g. "adsp" or "" */

    /* True once domain_info.type has been resolved by capability (e.g.
     * adsp-family LPASS vs HPASS) -- domain_info.type alone can't tell
     * "still the family-table placeholder" apart from "capability-queried
     * and genuinely this type", since HPASS is both. False = type is only
     * the family-table placeholder; callers needing the real type should
     * trigger classification (e.g. open a session) rather than trust it. */
    bool           type_classified;

    /* Cached DSP_IMAGE_CONFIG capability (enum dsp_image_config), 0 = not yet queried. */
    uint32_t       dsp_image_config;

    /* Raw /dev basename as discovered (e.g. "cdsp3", "gdsp0") -- the
     * "fastrpc-" prefix and "-secure" suffix stripped. Lets device-open
     * reconstruct both node paths for ANY discovered instance instead of
     * a fixed per-instance table. */
    char           dev_basename[MAX_DOMAIN_NAMELEN];

    /* Cached arch-specific DSP library search path, resolved once per
     * physical domain from ARCH_VER at domain-init time. Empty string =
     * not yet resolved / not available. */
    char           dsp_search_path[PATH_MAX];

    /* Cached shell file path that worked last time, per signed(0)/unsigned(1)
     * variant -- avoids re-walking DSP_LIBS_LOCATION/VENDOR_DSP_LOCATION on
     * every session of a domain whose shell isn't at the default location. */
    char           shell_path[2][PATH_MAX];
} fastrpc_domain_internal;

/*
 * Level-1 hash table node for one physical domain.
 * Keyed by logical_id (1000, 5000, 5001, etc.).
 */
struct fastrpc_domain_hash_node {
    fastrpc_domain_internal domain_obj;
    ADD_DOMAIN_HASH();          /* adds: int domain (=logical_id); UT_hash_handle hh; */
};

/*
 * Level-1 domain hash table, keyed by logical_id. Shared by
 * fastrpc_domains.c (registry/public API), fastrpc_domain_watcher.c (the
 * generic watcher thread), and the active discovery backend (today,
 * fastrpc_domain_discovery_devnode.c).
 */
DECLARE_HASH_TABLE_TYPE(fastrpc_domain, struct fastrpc_domain_hash_node)
extern fastrpc_domain_table g_domain_table;
struct fastrpc_domain_hash_node *domain_table_add(int logical_id);
struct fastrpc_domain_hash_node *domain_table_find(int logical_id);

/* Bound on distinct physical domains tracked in one discovery pass or
 * notification snapshot. */
#define FASTRPC_MAX_DISCOVERED_DOMAINS 64

/*
 * fastrpc_domain_filter_matches - check if a domain entry matches a filter.
 *
 * If domain_id >= 0, matches by exact domain id.
 * Otherwise matches by domain_type (FASTRPC_ALL_DOMAINS is a wildcard).
 */
static __inline bool fastrpc_domain_filter_matches(
    int domain_id,
    fastrpc_domain_type domain_type,
    const fastrpc_domain *domain_info)
{
    if (!domain_info)
        return false;
    if (domain_id >= 0)
        return domain_id == domain_info->id;
    if (domain_type == FASTRPC_ALL_DOMAINS)
        return true;
    return domain_type == domain_info->type;
}

/* fastrpc_domains.c exports */
void fastrpc_domain_table_init(void);
void fastrpc_domain_table_deinit(void);
int  fastrpc_discover_domains(void);
int  fastrpc_get_logical_id_for_legacy(int legacy_domain_id);
/*
 * Copy the matching Level-1 entry into *out while g_domain_table.mut is
 * held, instead of returning a pointer into the live node -- a caller
 * reading fields off that pointer after the lock was released could race
 * fastrpc_discover_domains()'s in-place field updates.
 * Returns false, *out untouched, if no match.
 */
bool fastrpc_get_domain_by_name(const char *name, size_t name_len,
                                 fastrpc_domain_internal *out);
bool fastrpc_get_domain_by_logical_id(int logical_id, fastrpc_domain_internal *out);
void fastrpc_domains_table_lock(void);
void fastrpc_domains_table_unlock(void);

/*
 * Parses a device basename (e.g. "cdsp3", "gdsp1", "hpass", "adsp") of the
 * form "<family><digits>" into a type + instance id; absent digits ==
 * instance 0. Shared with callers (e.g. the default listener's CLI
 * argument resolution) that need the same family/instance split discovery
 * itself uses, instead of re-deriving it ad hoc per family.
 */
bool fastrpc_parse_dev_family(const char *base, fastrpc_domain_type *type,
                               int *instance_id);

/*
 * Same as fastrpc_parse_dev_family(), but also overrides the placeholder
 * type with the real classified type if this basename has already been
 * discovered -- the override every caller that then computes a
 * "type*1000+instance_id" logical_id needs, so callers don't have to
 * re-derive it themselves (and can't forget to).
 */
bool fastrpc_resolve_dev_family(const char *base, fastrpc_domain_type *type,
                                 int *instance_id);

/* Maps a domain type to its name-prefix label (e.g. FASTRPC_HPASS ->
 * "hpass"), used to build the "<label><logical_id>" domain name. Shared so
 * fastrpc_set_domain_type() can rebuild "name" after reclassification. */
const char *domain_type_label(fastrpc_domain_type t);

/* Iterates logical ids present in the Level-1 domain table, in increasing
 * order; pass -1 to start. Returns -1 once exhausted. */
int fastrpc_next_logical_domain(int prev);

/*
 * Backward-compatibility conversion functions.
 * These allow old apps that pass legacy domain IDs (e.g. CDSP_DOMAIN_ID=3)
 * directly to APIs to be routed to the same dynamic session as new apps.
 */
int convert_legacy_domain_to_dynamic(int domain);
int convert_legacy_effec_domain_to_dynamic(int effec_domain);

/* Reclassifies a physical domain's type (e.g. adsp-family LPASS vs HPASS,
 * resolved from capability, not name). */
void fastrpc_set_domain_type(int logical_id, fastrpc_domain_type type);

/* Caches DSP_IMAGE_CONFIG per logical domain; queries the kernel once. */
uint32_t fastrpc_get_cached_image_config(int logical_id, int dev);

/* Caches an arch-specific DSP library search path per logical domain.
 * Read back via fastrpc_get_domain_by_logical_id()'s dsp_search_path field. */
void fastrpc_set_cached_dsp_search_path(int logical_id, const char *path);

/* Per-physical-domain shell path cache -- see shell_path[] above. */
bool fastrpc_get_cached_shell_path(int logical_id, int unsigned_shell,
                                   char *out, size_t out_len);
void fastrpc_set_cached_shell_path(int logical_id, int unsigned_shell,
                                   const char *path);

/* Domain-status notification API; callbacks fire on up/down change. */
void fastrpc_domain_status_notif_init(void);
void fastrpc_domain_status_notif_deinit(void);
void fastrpc_notify_domain_status(fastrpc_domain domain_info);
int  fastrpc_register_domain_status_notif(fastrpc_domain_notif_info *info);
int  fastrpc_deregister_domain_status_notif(fastrpc_domain_notif_info *info);

/* True if a session entry exists for the effective domain id */
bool fastrpc_is_valid_effec_domain(int effec_domain_id);

#define FASTRPC_SESSION_ID1  (4)

// URI string to choose Session 1.
#define FASTRPC_SESSION1_URI "&_session=1"

// URI string to choose a particular session. Session ID needs to be appended to Session uri.
#define FASTRPC_SESSION_URI "&_session="

// URI string of Domain. Domain name needs to be appended to domain URI.
#define FASTRPC_DOMAIN_URI "&_dom="

/*
 * Additional URI length for appending "&_dom=<name>&_session=<id>" to a
 * module URI. Covers the longest domain name (MAX_DOMAIN_NAMELEN) and a
 * full uint32 session id.
 */
#define FASTRPC_URI_BUF_LEN (strlen(FASTRPC_DOMAIN_URI) + MAX_DOMAIN_NAMELEN + \
			     strlen(FASTRPC_SESSION_URI) + 10 /* max digits in a uint32 session id */ \
			     + 1 /* NUL */)

/**
 * Maximum values of enums exposed in remote
 * header file to validate the user-input.
 * Update these values for any additions to
 * the corresponding enums.
 **/

/* Max value of remote_dsp_attributes, used to validate the attribute ID*/
#define FASTRPC_MAX_DSP_ATTRIBUTES DSP_IMAGE_CONFIG + 1

/* Max value of remote_mem_map_flags, used to validate the input flag */
#define REMOTE_MAP_MAX_FLAG REMOTE_MAP_MEM_STATIC + 1

#if !(defined __qdsp6__) && !(defined __hexagon__)
static __inline uint32_t Q6_R_cl0_R(uint32_t num) {
   int ii;
   for(ii = 31; ii >= 0; --ii) {
      if(num & (1 << ii)) {
         return 31 - ii;
      }
   }
   return 0;
}
#else
#include "hexagon_protos.h"
#include <types.h>
#endif

#define FASTRPC_INFO_SMMU   (1 << 0)

/* Session ID from an effective domain ID (dynamic or legacy) */
static __inline int get_session_id_from_domain_id(int domain_id) {
    if (IS_DYNAMIC_EFFEC_DOMAIN_ID(domain_id))
        return (domain_id) % EFFEC_DOMAIN_ID_MULTIPLIER;
    return (int)((domain_id) / NUM_DOMAINS);
}
#define GET_SESSION_ID_FROM_DOMAIN_ID(domain_id) get_session_id_from_domain_id(domain_id)

/*
 * From domain ID and session ID, get effective domain ID.
 * For dynamic domains: effec = logical_id * 100 + session
 * For legacy domains:  effec = domain + NUM_DOMAINS * session
 */
static __inline int get_effective_domain_id(int domain, int session) {
    if (IS_DYNAMIC_DOMAIN_ID(domain))
        return GET_DYNAMIC_EFFEC_DOMAIN_ID(domain, session);
    return domain + (NUM_DOMAINS * session);
}
#define GET_EFFECTIVE_DOMAIN_ID(domain, session) get_effective_domain_id(domain, session)

/*
 * normalize_effec_domain_id - convert a legacy effective domain ID to
 *   the dynamic equivalent when the Level-1 table has been populated.
 *
 * A legacy effective ID satisfies:
 *   - not dynamic (< FASTRPC_MIN_LOGICAL_DOMAIN_ID * EFFEC_DOMAIN_ID_MULTIPLIER)
 *   - not -1 (wildcard/all)
 *
 * If the Level-1 table has not been populated yet (Level-2 entries for the
 * dynamic domain do not exist), the legacy ID is returned unchanged so that
 * the existing legacy Level-2 session is used as a fallback.
 */
static __inline int normalize_effec_domain_id(int effec_id) {
    int dynamic;

    /* Already dynamic, -1 (all domains), or out of range — no change */
    if (effec_id < 0 || IS_DYNAMIC_EFFEC_DOMAIN_ID(effec_id))
        return effec_id;

    /* Only convert if it looks like a legacy effective ID */
    if (effec_id >= NUM_DOMAINS * 1000)
        return effec_id;  /* unknown range, leave as-is */

    dynamic = convert_legacy_effec_domain_to_dynamic(effec_id);

    /*
     * Only use the dynamic ID if a Level-2 session entry was pre-created
     * for it (i.e. the domain was discovered and its sessions initialized).
     * fastrpc_is_valid_effec_domain() checks the hlist hash table.
     */
    if (dynamic > 0 && dynamic != effec_id && fastrpc_is_valid_effec_domain(dynamic))
        return dynamic;

    /*
     * effec_id didn't decode to a real legacy-effective session above, but
     * its numeric range (FASTRPC_MIN_LOGICAL_DOMAIN_ID..FASTRPC_MAX_LOGICAL_DOMAIN_ID)
     * also overlaps bare dynamic logical domain ids (e.g. 5000 for
     * "adsp"/HPASS instance 0) -- callers that query a capability or send a
     * control request without ever opening a session pass the logical id
     * directly, not an effective id. Try that interpretation: session 0 of
     * a dynamic domain has its entry pre-created at discovery time (see
     * fastrpc_ensure_default_session()), so this only succeeds for a
     * genuinely discovered domain, not an arbitrary in-range number.
     */
    if (IS_DYNAMIC_DOMAIN_ID(effec_id)) {
        int effec0 = get_effective_domain_id(effec_id, 0);

        if (fastrpc_is_valid_effec_domain(effec0))
            return effec0;
    }

    return effec_id;
}

/*
 * From effective domain ID, get the routing domain ID.
 * For dynamic: returns the logical_id (e.g. 5001)
 * For legacy:  returns legacy domain ID (e.g. 3 for CDSP)
 */
static __inline int get_domain_from_effec_domain_id(int effec_id) {
    if (IS_DYNAMIC_EFFEC_DOMAIN_ID(effec_id))
        return GET_LOGICAL_FROM_DYNAMIC_EFFEC(effec_id);
    return effec_id % NUM_DOMAINS;
}
#define GET_DOMAIN_FROM_EFFEC_DOMAIN_ID(effec_dom_id) \
    get_domain_from_effec_domain_id(effec_dom_id)

/*
 * Check if given domain ID is valid:
 * - Legacy IDs: 0..NUM_DOMAINS-1
 * - Dynamic logical IDs: FASTRPC_MIN_LOGICAL_DOMAIN_ID..FASTRPC_MAX_LOGICAL_DOMAIN_ID
 */
#define IS_VALID_DOMAIN_ID(domain) \
    (((domain) >= 0 && (domain) < NUM_DOMAINS) || IS_DYNAMIC_DOMAIN_ID(domain))

/* Check if given effective domain ID has a session entry (see
 * fastrpc_is_valid_effec_domain()). Sessions are created when they are
 * reserved or first used, so there is no fixed range to compare against. */
#define IS_VALID_EFFECTIVE_DOMAIN_ID(domain) fastrpc_is_valid_effec_domain(domain)

/*
 * Check if effective domain ID represents a session other than 0.
 * For legacy:  any effec_id >= NUM_DOMAINS means session >= 1
 * For dynamic: session_id = effec_id % EFFEC_DOMAIN_ID_MULTIPLIER
 */
static __inline bool is_extended_domain_id(int effec_id) {
    if (IS_DYNAMIC_EFFEC_DOMAIN_ID(effec_id))
        return (effec_id % EFFEC_DOMAIN_ID_MULTIPLIER) >= 1;
    return effec_id >= NUM_DOMAINS;
}
#define IS_EXTENDED_DOMAIN_ID(domain) is_extended_domain_id(domain)

/* Loop thru list of all domain ids */
#define FOR_EACH_DOMAIN_ID(i) for(i = 0; i < NUM_DOMAINS; i++)

/*
 * Loop thru every effective domain id that has a session entry, in
 * increasing order. No lock is held while the body runs, so break and goto
 * are safe.
 */
#define FOR_EACH_EFFECTIVE_DOMAIN_ID(i) \
	for ((i) = fastrpc_next_effec_domain(-1); (i) >= 0; \
	     (i) = fastrpc_next_effec_domain(i))

/* True if a session entry exists for the effective domain id */
bool fastrpc_is_valid_effec_domain(int effec_domain_id);
/* Smallest existing effective domain id greater than prev, or -1 if none */
int fastrpc_next_effec_domain(int prev);

/**
 * @brief  PD initialization types used to create different kinds of PD
 * Attach is used for attaching the curent APPS process to the existing
 * PD (already up and running) on DSP.
 * Create allows the DSP to create a new user PD
 * Create static helps to attach to the audio PD on DSP
 * attach sensors is used to attach to the sensors PD running on DSP
**/
#define FASTRPC_INIT_ATTACH      0
#define FASTRPC_INIT_CREATE      1
#define FASTRPC_INIT_CREATE_STATIC  2
#define FASTRPC_INIT_ATTACH_SENSORS 3

// Attribute to specify the process is a debug process
#define FASTRPC_ATTR_DEBUG_PROCESS (1)

// Max length of the DSP PD name
#define MAX_DSPPD_NAMELEN  30

// Maximum attributes that a DSP PD can understand
#ifndef FASTRPC_MAX_DSP_ATTRIBUTES_FALLBACK
#define FASTRPC_MAX_DSP_ATTRIBUTES_FALLBACK  1
#endif

/**
  * @brief DSP thread specific information are stored here
  * priority, stack size are client configurable.
  * Internal fastRPC data structures
  **/
struct fastrpc_thread_params {
	uint32_t thread_priority;
	uint32_t stack_size;
	int reqID;
	int update_requested;
	sem_t r_sem;
};

/**
  * @brief Stores all DSP capabilities, cached once and used
  * in multiple places.
  * Internal fastRPC data structures
  **/
struct fastrpc_dsp_capabilities {
    uint32_t is_cached;                      //! Flag if dsp attributes are cached
    uint32_t dsp_attributes[FASTRPC_MAX_DSP_ATTRIBUTES_FALLBACK];
};

/**
  * @brief structure to hold fd and size of buffer shared with DSP,
  * which contains inital debug parameters that needs to be passed
  * during process initialization.
  **/
struct fastrpc_proc_sharedbuf_info {
   int buf_fd;
   int buf_size;
};

enum {
   FASTRPC_DOMAIN_STATE_CLEAN 	= 0,
   FASTRPC_DOMAIN_STATE_INIT 	= 1,
   FASTRPC_DOMAIN_STATE_DEINIT 	= 2,
};

/**
  * @brief FastRPC ioctl structure to set session related info
  **/
struct fastrpc_proc_sess_info {
   uint32_t domain_id;  /* Set the remote subsystem, Domain ID of the session  */
   uint32_t session_id; /* Unused, Set the Session ID on remote subsystem */
   uint32_t pd_type;    /* Set the process type on remote subsystem */
   uint32_t sharedcb;   /* Unused, Session can share context bank with other sessions */
};

/**
  * @enum defined for updating non-domain and reverse handle list
  **/
 typedef enum {
     NON_DOMAIN_LIST_PREPEND		=	0,
     NON_DOMAIN_LIST_DEQUEUE		=	1,
     REVERSE_HANDLE_LIST_PREPEND	=	2,
     REVERSE_HANDLE_LIST_DEQUEUE	=	3,
     DOMAIN_LIST_PREPEND			=	4,
     DOMAIN_LIST_DEQUEUE			=	5,
 } handle_list_update_id;

/**
  * @enum for remote handle control requests
  **/
enum fastrpc_control_type {
	FASTRPC_CONTROL_LATENCY			=	1,
	FASTRPC_CONTROL_SMMU			=	2,
	FASTRPC_CONTROL_KALLOC			=	3,
	FASTRPC_CONTROL_WAKELOCK		=	4,
	FASTRPC_CONTROL_PM				=	5,
	FASTRPC_CONTROL_RPC_POLL		=	7,
	FASTRPC_CONTROL_NOTIF_WAKE		=	9,
};

/**
  * @enum different types of remote invoke supported in fastRPC
  * internal datastructures.
  * INVOKE - only parameters allowed
  * INVOKE_ATTRS - INVOKE + additional process attributes
  * INVOKE_FD - INVOKE_ATTRS + file descriptor for each parameters
  * INVOKE_CRC - INVOKE_FD + CRC checks for each params
  * INVOKE_PERF - INVOKE_CRC + Performance counters from kernel and DSP
  **/
enum fastrpc_invoke_type {
	INVOKE,
	INVOKE_ATTRS,
	INVOKE_FD,
	INVOKE_CRC,
	INVOKE_PERF,
};

/**
  * @enum different types of mmap supported by fastRPC. internal datastructures.
  * MMAP - maps a 32bit address on DSP
  * MMAP_64 - 64bit address support
  * MEM_MAP - file descriptor support
  * MUNMAP - unmaps a 32bit address from DSP
  * MUNMAP_64 - 64bit address support
  * MEM_UNMAP - file descriptor support
  * MUNMAP_FD - Unmaps a file descriptor from DSP
  **/
enum fastrpc_map_type {
	MMAP,
	MUNMAP,
	MMAP_64,
	MUNMAP_64,
	MEM_MAP,
	MEM_UNMAP,
	MUNMAP_FD,
};

/**
  * @brief memory mapping and unmapping data structures used in 
  * mmap/munmap ioctls. internal datastructures.
  *  fastrpc_mem_map - used for storing memory map information
  *  fastrpc_mem_unmap - used while unmapping the memory from the
  *                      local data structures.
  **/
struct fastrpc_mem_map {
	int fd;			/* ion fd */
	int offset;		/* buffer offset */
	uint32_t flags;		/* flags defined in enum fastrpc_map_flags */
	int attrs;		/* buffer attributes used for SMMU mapping */
	uintptr_t vaddrin;	/* buffer virtual address */
	size_t length;		/* buffer length */
	uint64_t vaddrout;	/* [out] remote virtual address */
};

struct fastrpc_mem_unmap {
	int fd;			/* ion fd */
	uint64_t vaddr;		/* remote process (dsp) virtual address */
	size_t length;		/* buffer size */
};

struct fastrpc_map {
	int version;
	struct fastrpc_mem_map m;
};

/**
  * @brief handle_list is the global structure used to store all information
  * required for a specific domain on DSP. So, usually it is used as an array
  * of domains supported by this process. for eg: if a process loading this 
  * library is offloading to ADSP and CDSP, the array of eight handle_list is
  * created and index 0 and 3 are used to store all information about the PD.
  * Contains:
  *    nql - list of modules loaded (stubs) in this process.
  *    ql - list of modules loaded (stubs) using domains in this process.
  *    rql - list of modules loaded (skels) in this process.
  *    dsppd - Type of the process that should be created on DSP (specific domain)
  *    dsppdname - Name of the process
  *    sessionname - Name of the session, if more than one process created on same DSP
  *    kmem_support - Stores whether kernel can allocate memory for signed process
  *    dev - file descriptor returned by open(<fastrpc_device_node>)
  *    cphandle, msghandle, lsitenerhandle, remotectlhandle, adspperfhandle - static
  *            handles created for the stub files loaded by fastRPC.
  *    procattrs - Attributes for the DSP Process. Stores information like debug process,
  *            trace enablement, etc.
  *    qos, th_params, cap_info - stores information needed for DSP process. these are
  *            used by remote calls whenever needed.
  **/
struct handle_list {
	QList ql;         //Forward domains handles
   QList nql;        //Forward non-domains handles
   QList rql;        //Reverse handles
   pthread_mutex_t lmut;
	pthread_mutex_t mut;
	pthread_mutex_t init;
	pthread_mutex_t deinit_mut; // Serializes domain_init() against domain_deinit()
	int deinit_started;        // Set while domain_deinit() is tearing this session down
	uint32_t constCount;
	uint32_t domainsCount;
	uint32_t nondomainsCount;
	uint32_t reverseCount;
	uint32_t state;
	uint32_t ref;
	int dsppd;
	char dsppdname[MAX_DSPPD_NAMELEN];
	char sessionname[MAX_DSPPD_NAMELEN];
	int kmem_support;
	int dev;
	int setmode;
	uint32_t mode;
	uint32_t info;
	remote_handle64 cphandle;
	remote_handle64 msghandle;
	remote_handle64 listenerhandle;
	remote_handle64 remotectlhandle;
	remote_handle64 adspperfhandle;
	int procattrs;
	int adaptive_qos;
	struct fastrpc_thread_params th_params;
	int unsigned_module;
	bool pd_dump;
	int first_revrpc_done;
	int disable_exit_logs;
	struct fastrpc_dsp_capabilities cap_info;
	int trace_marker_fd;
	/* Capability flag to check if mapping DMA handle through reverse RPC is supported */
	int dma_handle_reverse_rpc_map_capability;
	uint32_t pd_initmem_size;  /** Initial memory allocated for remote userPD */
	uint32_t ctx_refs;   // Number of multi-domain contexts pinning this session
			     // (keeps the shared session alive across handle churn)
	uint32_t open_refs;  // In-flight multi-domain context create guard; blocks
			     // session teardown while a context is mid-setup
	bool is_session_reserved;   /** Set if session is reserved or used */
	/* buffer shared with DSP containing initial config parameters */
	void *proc_sharedbuf;
	/* current process shared buffer address to pack process params */
	uint32_t *proc_sharedbuf_cur_addr;
	/* Per-session wake-lock-enable flag (was the separate
	 * fastrpc_wake_lock_enable[] array). */
	uint32_t wake_lock_enable;
	/* Adds "int domain;" (the effective domain id, used as the hash key) and
	 * "UT_hash_handle hh;" so this struct can be an entry of the hlist
	 * hash table in fastrpc_apps_user.c. */
	ADD_DOMAIN_HASH();
};

/**
  * @brief Lookup-only accessor for a session's handle_list entry, defined in
  * fastrpc_apps_user.c. Returns NULL if the session has no entry.
  **/
struct handle_list *fastrpc_get_hlist_node(int domain);

/**
  * @brief Ensures a session-0 entry exists for a discovered logical domain,
  * defined in fastrpc_apps_user.c. Called from domain discovery so a
  * capability query or other no-session-opened caller can resolve a bare
  * logical domain id (see normalize_effec_domain_id()) without first
  * reserving or opening anything.
  **/
void fastrpc_ensure_default_session(int logical_domain);

/**
  * @brief API to get the DSP_SEARCH_PATH stored locally as static.
  * @get_path : get_path will be updated with the path stored in DSP_SEARCH_PATH locally.
  **/
const char* get_dsp_search_path();

/**
  * @brief API to map memory to the remote domain
  * @ fd: fd associated with this memory
  * @ flags: flags to be used for the mapping
  * @ vaddrin: input address
  * @ size: size of buffer
  * @ vaddrout: output address
  * returns 0 on success
  *
  **/
int remote_mmap64_internal(int fd, uint32_t flags, uint64_t vaddrin, int64_t size, uint64_t* vaddrout);

/**
 * @brief remote_get_info API to get DSP/Kernel capibility
 *
 * @param[in] domain: DSP domain
 * @param[in] attributeID: One of the DSP/kernel attributes from enum fastrpc_internal_attributes.
 * @param[out] capability: Result of the DSP/kernel capability.
 * @return Integer value. Zero for success and non-zero for failure.
 **/
int fastrpc_get_cap(uint32_t domain, uint32_t attributeID, uint32_t *capability);

/**
  * @brief Check whether error is because of fastrpc.
  * Either kernel driver or dsp.
  * @err: error code to be checked.
  * returns 0 on success i.e. rpc error.
  *
  **/
int check_rpc_error(int err);

/**
  * @brief Make IOCTL call to exit notif thread
  */
int fastrpc_exit_notif_thread(int domain);

// Kernel errno start
#define MIN_KERNEL_ERRNO 0
// Kernel errno end
#define MAX_KERNEL_ERRNO 135

/**
  * @brief Convert kernel to user error.
  * @nErr: Error from ioctl
  * @err_no: errno from kernel
  * returns user error
  **/

static __inline int convert_kernel_to_user_error(int nErr, int err_no) {
	if (!(nErr == AEE_EUNKNOWN && err_no && (err_no >= MIN_KERNEL_ERRNO && err_no <= MAX_KERNEL_ERRNO))) {
		return nErr;
	}

	switch (err_no) {
	case EIO:  /* EIO 5 I/O error */
	case ETOOMANYREFS: /* ETOOMANYREFS 109 Too many references: cannot splice */
	case EADDRNOTAVAIL: /* EADDRNOTAVAIL 99 Cannot assign requested address */
	case ENOTTY: /* ENOTTY 25 Not a typewriter */
	case EBADRQC: /* EBADRQC 56 Invalid request code */
		nErr = AEE_ERPC;
		break;
	case EFAULT: /* EFAULT 14 Bad address */
	case ECHRNG: /* ECHRNG 44 Channel number out of range */
	case EBADFD: /* EBADFD 77 File descriptor in bad state */
	case EINVAL: /* EINVAL 22 Invalid argument */
	case EBADF: /* EBADF 9 Bad file number */
	case EBADE: /* EBADE 52 Invalid exchange */
	case EBADR: /* EBADR 53 Invalid request descriptor */
	case EOVERFLOW: /* EOVERFLOW 75 Value too large for defined data type */
	case EHOSTDOWN: /* EHOSTDOWN 112 Host is down */
	case EEXIST: /* EEXIST 17 File exists */
	case EBADMSG: /* EBADMSG 74 Not a data message */
		nErr = AEE_EBADPARM;
		break;
	case ENXIO: /* ENXIO 6 No such device or address */
	case ENODEV: /* ENODEV 19 No such device*/
	case ENOKEY: /* ENOKEY 126 Required key not available */
		nErr = AEE_ENOSUCHDEVICE;
		break;
	case ENOBUFS: /* ENOBUFS 105 No buffer space available */
	case ENOMEM: /* ENOMEM 12 Out of memory */
		nErr = AEE_ENOMEMORY;
		break;
	case ENOSR: /* ENOSR 63 Out of streams resources */
	case EDQUOT: /* EDQUOT 122 Quota exceeded */
	case ETIMEDOUT: /* ETIMEDOUT 110 Connection timed out */
	case EUSERS: /* EUSERS 87 Too many users */
	case ESHUTDOWN: /* ESHUTDOWN 108 Cannot send after transport endpoint shutdown */
		nErr = AEE_EEXPIRED;
		break;
	case ENOTCONN:  /* ENOTCONN 107 Transport endpoint is not connected */
	case ECONNREFUSED: /* ECONNREFUSED 111 Connection refused */
		nErr = AEE_ECONNREFUSED;
		break;
	case ECONNRESET: /* ECONNRESET 104 Connection reset by peer */
	case EPIPE: /* EPIPE 32 Broken pipe */
		nErr = AEE_ECONNRESET;
		break;
	case EPROTONOSUPPORT: /* EPROTONOSUPPORT 93 Protocol not supported */
		nErr = AEE_EUNSUPPORTED;
		break;
	case EFBIG: /* EFBIG 27 File too large */
		nErr = AEE_EFILE;
		break;
	case EACCES: /* EACCES 13 Permission denied */
	case EPERM: /* EPERM 1 Operation not permitted */
		nErr = AEE_EBADPERMS;
		break;
  case ENOENT: /* No such file or directory */
    nErr = AEE_ENOSUCH;
  case EBUSY: /* Device or resource busy */
    nErr = AEE_EITEMBUSY;
	default:
		nErr = AEE_ERPC;
		break;
	}

	return nErr;
}

/**
  * @brief Get both secure and non-secure device names for a domain
  * @param domain_id: Domain ID
  * @param secure_name: Output pointer for secure device name
  * @param non_secure_name: Output pointer for non-secure device name
  **/
void get_domain_device_names(int domain_id, const char **secure_name, const char **non_secure_name);

/**
  * @brief utility APIs used in fastRPC library to get name, handle from domain 
  **/
int get_domain_from_name(const char *uri, uint32_t type);
int get_domain_from_handle(remote_handle64 local, int *domain);
int free_handle(remote_handle64 local);

/**
  * @brief APIs to return the newly allocated handles for all the static modules loaded
  **/
remote_handle64 get_adsp_current_process1_handle(int domain);
remote_handle64 get_adspmsgd_adsp1_handle(int domain);
remote_handle64 get_adsp_listener1_handle(int domain);
remote_handle64 get_remotectl1_handle(int domain);
remote_handle64 get_adsp_perf1_handle(int domain);

/**
  * @brief API to update non-domain and reverse handles list
  * @handle: handle to prepend or dequeue
  * @req: request id from enum handle_list_update_id
  * @domain: domain id
  * Prepend and dequeue operations can be performed on reverse and non-domain handle list
  * @returns: 0 on success, valid non-zero error code on failure
  *
  **/
int fastrpc_update_module_list(uint32_t req, int domain, remote_handle64 handle, remote_handle64 *local, const char *name);

/**
  * @brief functions to wrap ioctl syscalls for downstream and upstream kernel
  **/
int ioctl_init(int dev, uint32_t flags, int attr, unsigned char* shell, int shelllen, int shellfd, char* initmem, int initmemlen, int initmemfd, int tessiglen);
int ioctl_invoke(int dev, int req, remote_handle handle, uint32_t sc, void* pra, int* fds, unsigned int* attrs, unsigned int* crc, uint64_t* perf_kernel, uint64_t* perf_dsp);
int ioctl_invoke2_notif(int dev, int *domain, int *session, int *status);
int ioctl_mmap(int dev, int req, uint32_t flags, int attr, int fd, int offset, size_t len, uintptr_t vaddrin, uint64_t* vaddr_out);
int ioctl_munmap(int dev, int req, int attr, void* buf, int fd, int len, uint64_t vaddr);
int ioctl_getperf(int dev, int keys, void *data, int *datalen);
int ioctl_getinfo(int dev, uint32_t *info);
int ioctl_getdspinfo(int dev, int domain, uint32_t attr_id, uint32_t *cap);
int ioctl_setmode(int dev, int mode);
int ioctl_control(int dev, int ioctltype, void* ctrl);
int ioctl_signal_create(int dev, uint32_t signal, uint32_t flags);
int ioctl_signal_destroy(int dev, uint32_t signal);
int ioctl_signal_signal(int dev, uint32_t signal);
int ioctl_signal_wait(int dev, uint32_t signal, uint32_t timeout_usec);
int ioctl_signal_cancel_wait(int dev, uint32_t signal);
int ioctl_sharedbuf(int dev, struct fastrpc_proc_sharedbuf_info *sharedbuf_info);
int ioctl_session_info(int dev, struct fastrpc_proc_sess_info *sess_info);
int ioctl_optimization(int dev, uint32_t max_concurrency);

/*
 * Manage multi-domain context in kernel (register / remove)
 *
 * @param[in]     dev     : device for ioctl call
 * @param[in]     req     : type of context manage request
 * @param[in]     fds     : fastrpc device fds of the sessions to group
 *                          (setup only; one fd per session)
 * @param[in]     num_fds : number of session fds
 * @param[in/out] ctx     : kernel-generated context id. Output for setup,
 *                          input for remove.
 *
 * returns 0 on success
 */
int ioctl_mdctx_manage(int dev, int req, int *fds, unsigned int num_fds,
	uint64_t *ctx);

#endif // FASTRPC_INTERNAL_H
