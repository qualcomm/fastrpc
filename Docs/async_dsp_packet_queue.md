# Asynchronous DSP Packet Queue

## Overview

The Asynchronous DSP Packet Queue (*dspqueue*) is a queue-based, asynchronous inter-processor
communication API for exchanging data between the Application CPU and the Hexagon DSP (ADSP/CDSP).
It is a lower-level alternative to synchronous, IDL-based FastRPC calls, intended for clients that
need to queue up many requests on the DSP without waiting for each one to complete.

Benefits over regular FastRPC calls:

- Clients can queue multiple requests on the DSP without waiting for a response. This keeps the DSP
  occupied and can improve throughput regardless of per-message latency.
- Packets carry opaque byte-buffer messages; clients can use their own serialization instead of an
  IDL compiler.
- Clients directly control when buffer cache-maintenance operations take place.

Trade-offs to be aware of:

- Clients must marshal their own messages and trigger cache maintenance themselves. Regular FastRPC
  handles this automatically.
- dspqueue does not reduce latency for single-shot operations; throughput gains only show up when a
  client can keep multiple requests in flight.
- Buffers referenced in packets must already be mapped to the DSP's MMU/SMMU (e.g. via
  `fastrpc_mmap()`); dspqueue does not perform in-band buffer mapping.

This document covers the single-domain dspqueue API — a queue between the CPU and exactly one DSP
domain. Multi-domain dspqueue (one queue fanned out across multiple DSP domains via
`dspqueue_request()`) is covered separately.

## API Reference

All APIs are declared in [`inc/dspqueue.h`](../inc/dspqueue.h) and are available on both the CPU and
the DSP. All functions return `0` (`AEE_SUCCESS`) on success and a non-zero `AEEResult` error code on
failure.

| Function | Side | Description |
| --- | --- | --- |
| `dspqueue_create()` | CPU | Creates a new queue for a given DSP domain. |
| `dspqueue_export()` | CPU | Exports a queue so its ID can be passed to the DSP. |
| `dspqueue_import()` | DSP | Opens a local handle to a queue previously exported by the CPU. |
| `dspqueue_write()` / `dspqueue_write_noblock()` | CPU & DSP | Writes a packet to a queue; blocking or non-blocking variant. |
| `dspqueue_read()` / `dspqueue_read_noblock()` | CPU & DSP | Reads the next packet from a queue; blocking or non-blocking variant. |
| `dspqueue_peek()` / `dspqueue_peek_noblock()` | CPU & DSP | Inspects the next packet's flags/size without consuming it. |
| `dspqueue_write_early_wakeup_noblock()` | CPU & DSP | Sends a small "early wakeup" hint ahead of a real packet. |
| `dspqueue_get_stat()` | CPU & DSP | Reads queue statistics (packet/byte counts, early-wakeup stats). |
| `dspqueue_close()` | CPU & DSP | Closes a queue and frees its resources. |

```c
AEEResult dspqueue_create(int domain, uint32_t flags,
                           uint32_t req_queue_size, uint32_t resp_queue_size,
                           dspqueue_callback_t packet_callback,
                           dspqueue_callback_t error_callback,
                           void *callback_context,
                           dspqueue_t *queue);

AEEResult dspqueue_export(dspqueue_t queue, uint64_t *queue_id);

AEEResult dspqueue_import(uint64_t queue_id,
                           dspqueue_callback_t packet_callback,
                           dspqueue_callback_t error_callback,
                           void *callback_context,
                           dspqueue_t *queue);

AEEResult dspqueue_write(dspqueue_t queue, uint32_t flags,
                          uint32_t num_buffers, struct dspqueue_buffer *buffers,
                          uint32_t message_length, const uint8_t *message,
                          uint32_t timeout_us);

AEEResult dspqueue_write_noblock(dspqueue_t queue, uint32_t flags,
                                  uint32_t num_buffers, struct dspqueue_buffer *buffers,
                                  uint32_t message_length, const uint8_t *message);

AEEResult dspqueue_read(dspqueue_t queue, uint32_t *flags,
                         uint32_t max_buffers, uint32_t *num_buffers, struct dspqueue_buffer *buffers,
                         uint32_t max_message_length, uint32_t *message_length, uint8_t *message,
                         uint32_t timeout_us);

AEEResult dspqueue_read_noblock(dspqueue_t queue, uint32_t *flags,
                                 uint32_t max_buffers, uint32_t *num_buffers, struct dspqueue_buffer *buffers,
                                 uint32_t max_message_length, uint32_t *message_length, uint8_t *message);

AEEResult dspqueue_peek(dspqueue_t queue, uint32_t *flags, uint32_t *num_buffers,
                         uint32_t *message_length, uint32_t timeout_us);

AEEResult dspqueue_peek_noblock(dspqueue_t queue, uint32_t *flags, uint32_t *num_buffers,
                                 uint32_t *message_length);

AEEResult dspqueue_write_early_wakeup_noblock(dspqueue_t queue, uint32_t wakeup_delay, uint32_t packet_flags);

AEEResult dspqueue_get_stat(dspqueue_t queue, enum dspqueue_stat stat, uint64_t *value);

AEEResult dspqueue_close(dspqueue_t queue);
```

`dspqueue_create()`/`dspqueue_import()` take a `packet_callback`. If one is set, the library
delivers new-packet notifications on a dedicated callback thread and the client must use
`dspqueue_read_noblock()` from within that callback; blocking `dspqueue_read()` can only be used
on queues without a packet callback. This restriction does not apply to writes — blocking
`dspqueue_write()` can be used regardless of whether a packet callback is set.

### Buffer references

```c
struct dspqueue_buffer {
    uint32_t fd;     /* Buffer file descriptor, already mapped to the DSP */
    uint32_t size;   /* Buffer size in bytes; 0 = use the full mapped size */
    uint32_t offset; /* Offset within the mapped buffer */
    uint32_t flags;  /* See enum dspqueue_buffer_flags */
    union {
        void *ptr;       /* Populated by the framework on read */
        uint64_t address;
    };
};
```

Buffer flags (`enum dspqueue_buffer_flags`):

| Flag | Meaning |
| --- | --- |
| `DSPQUEUE_BUFFER_FLAG_REF` | Take a reference on a previously-mapped buffer. |
| `DSPQUEUE_BUFFER_FLAG_DEREF` | Release a reference on a previously-mapped buffer. |
| `DSPQUEUE_BUFFER_FLAG_FLUSH_SENDER` | Flush the buffer from the sender's caches before delivery. |
| `DSPQUEUE_BUFFER_FLAG_INVALIDATE_SENDER` | Invalidate the buffer from the sender's caches. |
| `DSPQUEUE_BUFFER_FLAG_FLUSH_RECIPIENT` | Flush the buffer from the recipient's caches. |
| `DSPQUEUE_BUFFER_FLAG_INVALIDATE_RECIPIENT` | Invalidate the buffer from the recipient's caches. |

A buffer must already be mapped to the DSP (e.g. with `fastrpc_mmap()`) using the same file
descriptor before it can be referenced in a packet; buffer references and their reference counts are
tracked per FD, not per sub-range.

### Packet flags

```c
enum dspqueue_packet_flags {
    DSPQUEUE_PACKET_FLAG_MESSAGE       = 0x0001, /* Packet contains a message */
    DSPQUEUE_PACKET_FLAG_BUFFERS       = 0x0002, /* Packet contains buffer references */
    DSPQUEUE_PACKET_FLAG_WAKEUP        = 0x0004, /* Early wakeup packet */
    DSPQUEUE_PACKET_FLAG_DRIVER_READY  = 0x0008, /* Currently unused */
    DSPQUEUE_PACKET_FLAG_USER_READY    = 0x0010, /* Packet is ready for userspace library consumption */
};
```

These are bitfield values, not mutually exclusive indices. `DSPQUEUE_PACKET_FLAG_MESSAGE`/
`DSPQUEUE_PACKET_FLAG_BUFFERS` are set automatically by `dspqueue_write()`/
`dspqueue_write_noblock()` based on whether `message_length`/`num_buffers` is non-zero, and reported
back on `flags` by the read calls. `DSPQUEUE_PACKET_FLAG_WAKEUP` identifies an early-wakeup packet
(see below).

### Limits and defaults

| Constant | Value | Meaning |
| --- | --- | --- |
| `DSPQUEUE_MAX_QUEUE_SIZE` | 16 MiB | Maximum size of a single request or response queue. |
| `DSPQUEUE_MAX_BUFFERS` | 64 | Maximum buffer references per packet. |
| `DSPQUEUE_MAX_MESSAGE_SIZE` | 64 KiB | Maximum message size per packet. |
| `DSPQUEUE_DEFAULT_REQ_SIZE` | 64 KiB | Default request-queue size when `req_queue_size` is 0. |
| `DSPQUEUE_DEFAULT_RESP_SIZE` | 16 KiB | Default response-queue size when `resp_queue_size` is 0. |
| `DSPQUEUE_MAX_PROCESS_QUEUES` | 64 | Maximum number of queues a process can have open on a given domain at once. |
| `DSPQUEUE_TIMEOUT_NONE` | 0xffffffff | Block indefinitely in blocking read/write calls. |

Large payloads should be passed as mapped buffers via `struct dspqueue_buffer` instead of inline in
the message.

## Call Flow

```mermaid
sequenceDiagram
    participant CPU as CPU client
    participant DSP as DSP client
    CPU->>CPU: dspqueue_create()
    CPU->>CPU: dspqueue_export() -> queue_id
    CPU->>DSP: FastRPC call carrying queue_id
    DSP->>DSP: dspqueue_import(queue_id)
    CPU->>DSP: dspqueue_write() / dspqueue_write_noblock()
    Note over DSP: dspqueue_read() or packet_callback
    DSP->>DSP: process request
    DSP->>CPU: dspqueue_write() (response)
    Note over CPU: dspqueue_read() or packet_callback
    DSP->>DSP: dspqueue_close()
    CPU->>CPU: dspqueue_close()
```

1. The CPU client creates a queue with `dspqueue_create()`, then exports it with `dspqueue_export()`
   to get a `queue_id`.
2. The CPU client passes the `queue_id` to the DSP, typically as an argument on a regular FastRPC
   call. The DSP client calls `dspqueue_import(queue_id, ...)` to get its own handle to the same
   queue.
3. The CPU client writes request packets with `dspqueue_write()`/`dspqueue_write_noblock()`. A
   non-blocking write returns immediately once the packet is queued; it does not wait for the DSP to
   consume it.
4. The DSP client reads packets with `dspqueue_read()`/`dspqueue_read_noblock()`, or is notified via
   its `packet_callback` if one was registered. If the queue already has a packet, the call returns
   immediately; otherwise a blocking read waits for one.
5. The DSP client writes response packets back to the CPU the same way, and the CPU reads them.
6. The DSP client must close its handle with `dspqueue_close()` first; the CPU client closes its own
   handle afterward, once it is done with the queue.

## Early Wakeup Packets

dspqueue is not designed to reduce single-shot latency, but it does provide a way to reduce the
*observed* latency of a response: a sender can write a small early-wakeup packet shortly before the
real response packet is ready. This lets the recipient start coming out of a low-power or blocked
state while the sender finishes preparing the actual packet, in parallel.

```c
AEEResult dspqueue_write_early_wakeup_noblock(dspqueue_t queue, uint32_t wakeup_delay, uint32_t packet_flags);
```

- `wakeup_delay` is the expected time, in microseconds, until the real packet is available; pass 0
  if unknown. The recipient can use this to decide how long to actively wait.
- `packet_flags` should match the flags of the upcoming real packet, if known.

When the recipient receives an early-wakeup packet, the framework consumes it internally and then
actively waits for the real packet for a short period. Sending the hint too early wastes power
(the recipient spins waiting); sending it too late loses the benefit.

Two statistics help tune this:

```c
dspqueue_get_stat(queue, DSPQUEUE_STAT_EARLY_WAKEUP_WAIT_TIME, &val);
dspqueue_get_stat(queue, DSPQUEUE_STAT_EARLY_WAKEUP_MISSES, &val);
```

- `DSPQUEUE_STAT_EARLY_WAKEUP_WAIT_TIME` — accumulated time (microseconds) spent actively waiting
  for the real packet after an early-wakeup hint.
- `DSPQUEUE_STAT_EARLY_WAKEUP_MISSES` — number of times the real packet did not show up within the
  active-wait window, counted as a miss.

Both of these accumulate over time; reading one resets its accumulator to zero. The full set of
statistics available via `dspqueue_get_stat()`:

| Statistic | Meaning | Resets on read |
| --- | --- | --- |
| `DSPQUEUE_STAT_READ_QUEUE_PACKETS` | Number of packets currently in the read queue. | No |
| `DSPQUEUE_STAT_READ_QUEUE_BYTES` | Number of bytes currently in the read queue. | No |
| `DSPQUEUE_STAT_WRITE_QUEUE_PACKETS` | Number of packets currently in the write queue. | No |
| `DSPQUEUE_STAT_WRITE_QUEUE_BYTES` | Number of bytes currently in the write queue. | No |
| `DSPQUEUE_STAT_EARLY_WAKEUP_WAIT_TIME` | Accumulated early-wakeup active-wait time (microseconds). | Yes |
| `DSPQUEUE_STAT_EARLY_WAKEUP_MISSES` | Accumulated count of early-wakeup misses. | Yes |
| `DSPQUEUE_STAT_SIGNALING_PERF` | Signaling mechanism in use for this queue (see `inc/dspqueue.h`). | No |

## Using dspqueue on the DSP

The DSP-side client is a mirror image of the CPU side: it imports the queue it was handed over
FastRPC, then uses the same read/write/peek/close API to exchange packets.

```c
dspqueue_t queue;

/* dsp_queue_id is received from the CPU over a regular FastRPC call */
dspqueue_import(dsp_queue_id, packet_callback, error_callback, context, &queue);

/* Inside packet_callback (or in a loop using blocking dspqueue_read()):
   drain all available packets with dspqueue_read_noblock() until it
   returns AEE_EWOULDBLOCK, then respond with dspqueue_write()/
   dspqueue_write_noblock() as needed. */

dspqueue_close(queue);
```

Guidelines:

- If a `packet_callback` was passed to `dspqueue_import()`, every invocation should loop over
  `dspqueue_read_noblock()` until it returns `AEE_EWOULDBLOCK`, since more than one packet may have
  arrived since the callback last ran.
- Buffers referenced in an incoming packet should not be assumed to stay valid past the read that
  delivered them; take or drop references (`DSPQUEUE_BUFFER_FLAG_REF`/`DSPQUEUE_BUFFER_FLAG_DEREF`)
  and cache-maintenance flags as needed when writing the response.
- Call `dspqueue_close()` when the DSP-side work is done; it releases the local handle and waits for
  any in-flight callbacks to finish.

## Using dspqueue on the CPU

```c
dspqueue_t queue;
uint64_t dsp_queue_id;

dspqueue_create(domain_id, 0, req_queue_size, resp_queue_size,
                 packet_callback, error_callback, context, &queue);
dspqueue_export(queue, &dsp_queue_id);

/* Pass dsp_queue_id to the DSP over a regular FastRPC call so it can dspqueue_import() it */

dspqueue_write(queue, 0, num_buffers, buffers, message_length, message, timeout_us);

/* Responses arrive either via packet_callback, or by calling
   dspqueue_read()/dspqueue_read_noblock() directly if no callback was set */

dspqueue_close(queue);
```

Guidelines:

- `req_queue_size`/`resp_queue_size` of `0` fall back to `DSPQUEUE_DEFAULT_REQ_SIZE`/
  `DSPQUEUE_DEFAULT_RESP_SIZE`.
- `dspqueue_export()` only needs to be called once per queue, as long as the queue stays alive.
  The resulting `queue_id` is tied to that specific live queue, not a persistent identifier — if
  the DSP process restarts or crashes, the queue's `error_callback` fires and the queue is no
  longer usable. Recovery means closing the dead queue with `dspqueue_close()`, creating a new one
  with `dspqueue_create()`, and exporting it again to get a new `queue_id`; the old `queue_id`
  cannot be reused.
- If a `packet_callback` is registered, the client needs its own synchronization (e.g. a semaphore or
  condition variable) to know when an expected response has arrived, since the callback runs on a
  separate thread.

## Further Reading

- [`inc/dspqueue.h`](../inc/dspqueue.h) — full API reference with Doxygen-style comments for every
  function, struct, and enum described above.
