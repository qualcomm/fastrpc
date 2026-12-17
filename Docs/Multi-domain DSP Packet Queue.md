# Multi-domain DSP Packet Queue

## Overview

Multi-domain dspqueue extends the [Asynchronous DSP Packet Queue](Asynchronous%20DSP%20Packet%20Queue.md)
(*dspqueue*) API so that a single logical queue can fan a packet out to more than one DSP domain at
once, and collect the responses from each domain as they arrive. This document only covers that
delta — context creation, multi-domain queue (MDQ) creation, and the handful of functions whose
behavior changes on an MDQ. Everything else (packet/buffer-reference format, early wakeup packets,
signaling, `dspqueue_close()` semantics on a single domain, etc.) is unchanged and documented in the
single-domain doc linked above; read that first if you haven't already.

An MDQ is created through `dspqueue_request()` rather than `dspqueue_create()`. Once created, it
behaves like an array of single-domain queues — one per DSP domain — wrapped behind a single handle:
a write is delivered to every domain's own request queue, and a read returns the next available
response from any one domain. This fan-out is done by the dspqueue framework itself and does not
depend on any particular DSP hardware feature being present.

Before creating a multi-domain context, check whether the target DSP domains support the multicast
widget feature — see [Checking Multicast Widget Support](#checking-multicast-widget-support) below.
Multi-domain context/queue is only effective as intended when used this way: the capability check
should come first, and the context should then be created over domains that report support.

## Checking Multicast Widget Support

`inc/remote.h` defines an attribute, `MCID_MULTICAST`, documented as "Multicast widget programming".
It can be queried per domain with `remote_handle_control()` using the `DSPRPC_GET_DSP_INFO` request
and a `remote_dsp_capability` struct:

```c
typedef struct remote_dsp_capability {
    uint32_t domain;       /* [in]: DSP domain to query */
    uint32_t attribute_ID; /* [in]: Capability to query, e.g. MCID_MULTICAST */
    uint32_t capability;   /* [out]: 1 if supported, 0 if not */
} fastrpc_capability;
```

```c
fastrpc_capability cap = { .domain = CDSP_DOMAIN_ID, .attribute_ID = MCID_MULTICAST };
int nErr = remote_handle_control(DSPRPC_GET_DSP_INFO, &cap, sizeof(cap));
/* cap.capability == 1 means the domain reports multicast widget support */
```

Check this capability on each candidate domain before creating a multi-domain context on them — a
multi-domain context/queue is built around taking advantage of this feature, so the check should be
the first step, and the context should be created over the domains that report `MCID_MULTICAST`
support. On domains that report support, the DSP-side job can use the multicast widget to exchange
data directly with other domains in hardware instead of relaying every exchange back through the
HLOS/CPU; DSP-side APIs for programming the widget itself are not yet part of this public header set
and will be documented once those headers are upstreamed.

## Creating a Multi-domain Context

The CPU client must have a *multi-domain context* that groups the target DSP domains together
before it can create a multi-domain queue. This is obtained through `remote_session_control()` using
the `FASTRPC_CONTEXT_CREATE` request, declared in [`inc/remote.h`](../inc/remote.h):

```c
typedef struct fastrpc_context_create {
    uint32_t *effec_domain_ids; /* [in]: Effective domain IDs to include in the context */
    uint32_t num_domain_ids;    /* [in]: Number of entries in effec_domain_ids */
    uint64_t flags;             /* [in]: Unused, set to 0 */
    uint64_t ctx;                /* [out]: Multi-domain context handle */
} fastrpc_context_create;

int remote_session_control(uint32_t req, void *data, uint32_t datalen);
```

```c
uint32_t domains[] = { CDSP_DOMAIN_ID, CDSP_DOMAIN_ID + 1 };
fastrpc_context_create ctx_create = {
    .effec_domain_ids = domains,
    .num_domain_ids = sizeof(domains) / sizeof(domains[0]),
    .flags = 0,
};
int nErr = remote_session_control(FASTRPC_CONTEXT_CREATE, &ctx_create, sizeof(ctx_create));
/* ctx_create.ctx now holds the context handle to use with dspqueue_request() */
```

A domain ID can't be added to an existing context after it's created. When the context is no longer
needed, release it with `FASTRPC_CONTEXT_DESTROY`:

```c
typedef struct fastrpc_context_destroy {
    uint64_t ctx;   /* [in]: Multi-domain context handle */
    uint64_t flags; /* [in]: Unused, set to 0 */
} fastrpc_context_destroy;
```

```c
fastrpc_context_destroy ctx_destroy = { .ctx = ctx_create.ctx, .flags = 0 };
remote_session_control(FASTRPC_CONTEXT_DESTROY, &ctx_destroy, sizeof(ctx_destroy));
```

## Creating the Queue

With a multi-domain context in hand, create the queue through `dspqueue_request()` with the
`DSPQUEUE_CREATE` request, declared in [`inc/dspqueue.h`](../inc/dspqueue.h):

```c
typedef enum {
    DSPQUEUE_CREATE, /* Create a multi-domain dspqueue */
} dspqueue_request_req_id;

typedef struct dspqueue_create_req {
    uint64_t ctx;                             /* [in]: Multi-domain context from FASTRPC_CONTEXT_CREATE */
    uint64_t flags;                           /* [in]: Unused */
    uint32_t req_queue_size;                  /* [in]: Request queue size in bytes; 0 = system default */
    uint32_t resp_queue_size;                 /* [in]: Per-domain response queue size in bytes; 0 = system default */
    uint32_t priority;                        /* [in]: Unused */
    dspqueue_mdq_callback_t packet_callback;  /* [in]: Called when a response packet is available */
    dspqueue_mdq_callback_t error_callback;   /* [in]: Called on unrecoverable errors; NULL to disable */
    void *callback_context;                   /* [in]: Context pointer passed to both callbacks */
    dspqueue_t queue;                          /* [out]: Resulting multi-domain queue handle */
    uint64_t *ids;                             /* [out]: Caller-allocated array of per-domain queue IDs */
    uint32_t num_ids;                          /* [in]: Size of ids[], must equal the domain count */
} dspqueue_create_req;

typedef struct dspqueue_request_payload {
    dspqueue_request_req_id id;
    union {
        dspqueue_create_req create;
    };
} dspqueue_request_payload;

int dspqueue_request(dspqueue_request_payload *req);
```

```c
uint64_t queue_ids[2] = { 0 };
dspqueue_create_req create = {
    .ctx = ctx_create.ctx,
    .req_queue_size = 0,
    .resp_queue_size = 0,
    .packet_callback = my_packet_callback,
    .error_callback = my_error_callback,
    .callback_context = NULL,
    .ids = queue_ids,
    .num_ids = 2,
};
dspqueue_request_payload req = { .id = DSPQUEUE_CREATE, .create = create };
int nErr = dspqueue_request(&req);
/* create.queue is the multi-domain queue handle; queue_ids[] holds a queue ID per domain */
```

A few differences from single-domain queue creation (see the single-domain doc for the baseline
behavior of `dspqueue_create()`/`dspqueue_export()`):

- `dspqueue_create()` cannot be used to create a multi-domain queue — use `dspqueue_request()` instead.
- `dspqueue_export()` is not required (and returns `AEE_EUNSUPPORTED` if called) on a multi-domain
  queue: the per-domain queue IDs are returned directly in `ids[]`.
- `resp_queue_size` applies per domain — one response queue of that size is created for each domain.

Send each entry of `queue_ids[]` to its corresponding DSP domain (e.g. as an argument on a regular
FastRPC call to that domain), so the DSP-side code can import it with `dspqueue_import()` exactly as
it would for a single-domain queue — domain fan-out is transparent to the DSP-side code.

## Callbacks with Domain Info

Multi-domain queues use a different callback signature than single-domain queues, which reports
which domain triggered the callback:

```c
/* Single-domain callback */
typedef void (*dspqueue_callback_t)(dspqueue_t queue, AEEResult error, void *context);

/* Multi-domain callback */
typedef void (*dspqueue_mdq_callback_t)(dspqueue_t queue, AEEResult error,
    void *context, int logical_id, int effec_domain_id);
```

- `logical_id` — the index (0 to domain count − 1) of the domain within the multi-domain context, in
  the same order as `effec_domain_ids` was given to `FASTRPC_CONTEXT_CREATE`.
- `effec_domain_id` — the effective domain ID of the remote session that produced the callback.

`packet_callback` on a multi-domain queue can be invoked concurrently from multiple threads when
responses from more than one domain are available at the same time; the client is expected to drain
each available response packet.

## Behavioral Differences on an MDQ

Everything else about reading, writing, and closing a queue works the same way it does for a
single-domain queue (see the single-domain doc) — these are the only differences on a handle
returned from `dspqueue_request(DSPQUEUE_CREATE)`:

| Function | Multi-domain behavior |
| --- | --- |
| `dspqueue_write()` / `dspqueue_write_noblock()` | The packet is delivered to every domain the queue was created on. If any domain can't receive it, the queue is left in a bad state and can no longer be used — close it and create a new one. |
| `dspqueue_read_noblock()` | Returns the response packet from the first domain that has one. If more than one domain has a pending response, call it repeatedly to drain all of them. |
| `dspqueue_read()` (blocking) | Not supported on a queue spanning more than one domain. |
| `dspqueue_peek_noblock()` | Returns packet info from the first domain that has one; consume it via read before peeking again. |
| `dspqueue_peek()` (blocking) | Not supported on a queue spanning more than one domain. |
| `dspqueue_get_stat()` | Not supported on a queue spanning more than one domain. |
| `dspqueue_write_early_wakeup_noblock()` | Sent to every domain the queue was created on. |
| `dspqueue_close()` | Supported on multi-domain queues; closes the queue on every domain. |

## Limits and Caveats

- **Domain-combination overlap** — a new multi-DSP queue whose domain set partially overlaps with an
  already-active multi-domain combination is rejected (`AEE_EPROCESSEXHAUSTED`). A queue created with
  the *exact same* domain set as an existing one is allowed to coexist. Queues whose domains all
  resolve to the same physical DSP (multiple sessions on one DSP) are exempt from this check.
- **No ordering guarantee** — there is no guaranteed order in which responses from different domains
  become available; read calls return whichever domain's response arrived first.
- **Partial write failure is unrecoverable** — if a write succeeds on some domains but fails on
  others, the queue must be closed and a new one created; the packet can't be retracted from the
  domains that already received it.
- **Blocking calls are limited to single-domain membership** — `dspqueue_read()`, `dspqueue_peek()`,
  and `dspqueue_get_stat()` only work when the queue was created on exactly one domain ID. This is a
  count check, not a physical-DSP check: a queue created over two domain IDs that happen to resolve to
  the same physical DSP (multiple sessions on one DSP) still has more than one domain ID and is subject
  to the same restriction. Use the non-blocking variants for any queue created with more than one
  domain ID.

## Further Reading

- [Asynchronous DSP Packet Queue](Asynchronous%20DSP%20Packet%20Queue.md) — the single-domain dspqueue
  API this document builds on: packet/buffer-reference format, early wakeup packets, full call flow,
  and CPU/DSP usage guidelines. Read this first.
- [`inc/dspqueue.h`](../inc/dspqueue.h) — full dspqueue API reference, including `dspqueue_request()`
  and the multi-domain-specific doc-comments on each function.
- [`inc/remote.h`](../inc/remote.h) — `remote_session_control()`, `fastrpc_context_create`, and
  `fastrpc_context_destroy`.
