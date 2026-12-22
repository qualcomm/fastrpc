# Multi-Domain DSP Packet Queue

# Introduction

This document extends [Asynchronous DSP Packet Queue](async_dsp_packet_queue.md) (*dspqueue*) with support for a single logical queue spanning **multiple DSPs** at once — a *multi-domain dspqueue* (MDQ). It assumes familiarity with the single-domain *dspqueue* API and only describes what changes for the multi-DSP case.

A multi-domain dspqueue lets a client fan a single request out to several DSPs (e.g. two or more independent CDSP/NSP cores) with one `dspqueue_write()` call, and collect each DSP's response as it becomes available, instead of managing a separate queue and request/response pairing per DSP by hand.

# Multi-Domain Context

Before an MDQ can be created, the client must first obtain a **multi-domain context**: a kernel-generated handle that groups a set of DSP sessions (one per participating domain) into a single logical workload and registers that grouping with each DSP's Secure Resource Manager (SRM). SRM uses this registration to coordinate shared hardware resources (e.g. VTCM) across the DSPs that are part of the same context.

A context is created and destroyed through `remote_session_control()`, using the `FASTRPC_CONTEXT_CREATE`/`FASTRPC_CONTEXT_DESTROY` request IDs:

```c
int remote_session_control(uint32_t req, void *data, uint32_t datalen);
```

Both request IDs take/return the following structs, defined in `inc/remote.h`:

```c
typedef struct fastrpc_context_create {
    uint32_t *effec_domain_ids; // [in] effective domain IDs of the sessions to group
    uint32_t num_domain_ids;    // [in] number of entries in effec_domain_ids
    uint64_t flags;             // [in] unused
    uint64_t ctx;               // [out] kernel-generated context handle
} fastrpc_context_create;

typedef struct fastrpc_context_destroy {
    uint64_t ctx;   // [in] context to destroy
    uint64_t flags; // [in] unused
} fastrpc_context_destroy;
```

For a true multi-domain context, `effec_domain_ids` names one session on each of two or more distinct physical DSPs — e.g. sessions on two distinct CDSP/NSP cores. The kernel allocates a context ID, notifies each participating DSP's rootPD of the new context, and returns the ID in `fastrpc_context_create.ctx`. That ID is the only thing the client needs to carry forward; it is what gets passed to the MDQ create call below.

The session that calls `remote_session_control(FASTRPC_CONTEXT_CREATE, ...)` owns the resulting context: it is the one responsible for eventually destroying it with `remote_session_control(FASTRPC_CONTEXT_DESTROY, ...)`, including on the error paths described below.

## Constraint: one PD per DSP

A multi-domain context currently supports **only one PD (session) per core**: each entry in `effec_domain_ids` must be on a distinct physical DSP. Passing more than one entry for the same DSP in a single context is rejected with `AEE_EBADPARM`.

This is not a limit on how many PDs can run on a core in general — other PDs on that core keep running independently, outside the context, same as always. It is specific to what a single multi-domain context can group together: the context's SRM registration coordinates a shared hardware resource pool (e.g. VTCM) per *core*, not per PD, so adding a second PD from a core already in the context would just contend for the same resource pool the first one already represents — no additional DSP, no additional capacity, no benefit.

# SSR and PD-Crash Handling

A multi-domain context has no partial-failure mode: it is all-or-none. If one of the DSPs in the context goes through Subsystem Restart (SSR) or its process domain (PD) crashes, the context as a whole is no longer valid, even though the other domains may still be healthy.

- Each per-domain queue surfaces the failure independently through its own `error_callback` invocation (`logical_id`/`effec_domain_id` identify which domain failed), reported as `AEE_ECONNRESET` for SSR.
- The failure of one domain does not get silently absorbed by the others — the MDQ as a whole moves to a bad state once any member domain fails, since a write that only reaches the surviving domains is no longer the fan-out-to-all-domains semantic the MDQ promises.
- It is the owning session's responsibility to treat this as an all-or-none teardown: on receiving an error/SSR callback for any domain, close the MDQ and destroy the context, then recreate both from scratch if the workload needs to continue. There is no API to drop just the failed domain and keep the rest of the context running.

# Creating and Using a Multi-Domain dspqueue

## Call Flow

1. The client creates a multi-domain context over the target domains (`remote_session_control(FASTRPC_CONTEXT_CREATE, ...)`).
2. The client creates the MDQ against that context (`dspqueue_request(DSPQUEUE_CREATE, ...)`). Internally this creates one single-domain *dspqueue* per participating DSP and returns a single queue handle that wraps all of them.
3. The client writes to the MDQ (`dspqueue_write()` / `dspqueue_write_noblock()`). The packet is delivered to **every** domain in the context.
4. The client reads from the MDQ (`dspqueue_read_noblock()`), once per domain, to drain each domain's response as it arrives.
5. The client tears the MDQ and the context down (`dspqueue_close()`, then `remote_session_control(FASTRPC_CONTEXT_DESTROY, ...)`).

## Creating the Queue

```c
AEEResult dspqueue_request(dspqueue_request_payload *req);
```

```c
typedef struct dspqueue_create_req {
    uint64_t ctx;                             // [in] context from remote_session_control(FASTRPC_CONTEXT_CREATE, ...)
    uint64_t flags;                           // [in] unused
    uint32_t req_queue_size;                  // [in] request queue size per domain, or 0 for default
    uint32_t resp_queue_size;                 // [in] response queue size per domain, or 0 for default
    uint32_t priority;                        // [in] unused
    dspqueue_mdq_callback_t packet_callback;  // [in] called when a packet is available on any domain
    dspqueue_mdq_callback_t error_callback;   // [in] called on an unrecoverable error on any domain
    void *callback_context;                   // [in] opaque pointer passed back to the callbacks
    dspqueue_t queue;                          // [out] resulting multi-domain queue handle
    uint64_t *ids;                             // [out] caller-allocated array, one DSP-side queue ID per domain
    uint32_t num_ids;                          // [in] number of entries in ids; must match the context's domain count
} dspqueue_create_req;
```

The multi-domain callback carries the domain the packet/error came from, which the single-domain callback has no need for:

```c
typedef void (*dspqueue_mdq_callback_t)(dspqueue_t queue, AEEResult error,
    void *context, int logical_id, int effec_domain_id);
```

`logical_id` is the domain's position within the context (0, 1, ...); `effec_domain_id` is the effective domain ID of the DSP that produced the callback.

## Writing

```c
AEEResult dspqueue_write(dspqueue_t queue, uint32_t flags, uint32_t num_buffers,
    struct dspqueue_buffer *buffers, uint32_t message_length, const uint8_t *message,
    uint32_t timeout_us);
AEEResult dspqueue_write_noblock(dspqueue_t queue, uint32_t flags, uint32_t num_buffers,
    struct dspqueue_buffer *buffers, uint32_t message_length, const uint8_t *message);
```

A write on an MDQ handle is fanned out unchanged to every domain's underlying single-domain queue. The write only succeeds if it succeeds on all domains; if any domain's write fails, the MDQ is left in a bad state and must be closed and recreated.

## Reading

```c
AEEResult dspqueue_read_noblock(dspqueue_t queue, uint32_t *flags, uint32_t max_buffers,
    uint32_t *num_buffers, struct dspqueue_buffer *buffers, uint32_t max_message_length,
    uint32_t *message_length, uint8_t *message);
```

A non-blocking read on an MDQ handle returns the first available response from any domain, and reports which domain it came from via the packet callback (or via `logical_id`/`effec_domain_id` once the corresponding multi-domain callback fires). Since each domain produces its own, independent response, the client must call `dspqueue_read_noblock()` repeatedly — once per expected response — to drain all domains.

The blocking `dspqueue_read()` also works on a multi-domain queue: it blocks until a response from any domain is available, the same way `dspqueue_read_noblock()` does for a non-blocking caller.

## Teardown

```c
AEEResult dspqueue_close(dspqueue_t queue);
int remote_session_control(uint32_t req, void *data, uint32_t datalen); // req = FASTRPC_CONTEXT_DESTROY
```

Closing the MDQ handle closes every per-domain queue it wraps. The context should be destroyed only after the MDQ built on it has been closed.

# Code Structure

- CPU-side multi-domain context management: `src/fastrpc_context.c`, `inc/fastrpc_context.h`
- CPU-side MDQ create/write/read: `src/dspqueue/dspqueue_cpu.c` (multi-domain queue is a thin fan-out/fan-in wrapper over the existing single-domain *dspqueue* implementation — no new wire protocol for the queue data path itself)
- Public API: `inc/dspqueue.h`, `inc/dspqueue_shared.h`
- Kernel: a single ioctl registers/tears down the multi-domain context with each participating DSP's rootPD; no kernel involvement in the per-packet read/write path, which stays on the existing single-domain *dspqueue* shared-memory signaling path described in [Asynchronous DSP Packet Queue](async_dsp_packet_queue.md).

# Further Reading

- [Asynchronous DSP Packet Queue](async_dsp_packet_queue.md) — single-domain *dspqueue* design (memory layout, packet format, signaling)
