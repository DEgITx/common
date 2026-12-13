# 0005. Metrics: plain atomics, a registry of stable references, programming errors are fatal

Status: Accepted
Date: 2026-12-13

## Context
dxdaemon serves `/metrics` for Prometheus and needs counters, gauges and latency histograms
from every subsystem; librats will count packets and bytes on hot network paths. ARCHITECTURE
§6.7 asks for lock-free metrics, a registry with labels, Prometheus text and a JSON snapshot.
None of the reference projects has metrics, so this is new code.

The forces:
- updates sit on hot paths and must not lock or allocate;
- the library and the application register metrics independently (no plumbing), yet tests need
  isolated registries;
- metric names and label names are written in code; label values may be untrusted text (feed
  titles, peer addresses);
- the exposition is read by tools that break on malformed text.

## Decision
1. **Metrics are plain relaxed atomics, one per value.**
   - `Counter` is an unsigned 64-bit integer: an increment is one atomic add, exact, and
     counts of requests and bytes are integers anyway. A fractional total uses a `Gauge`.
   - `Gauge` is a `double` (as in Prometheus); `add` is a compare-and-swap loop, because
     `atomic<double>::fetch_add` is not available on every standard library we target.
   - `Histogram` has fixed upper bounds ("le" semantics), per-bucket counts and a sum. The total
     count is the sum of the buckets, so a snapshot is always consistent with itself; only the
     sum may lag by in-flight observations. NaN observations are ignored, so one bad value does
     not poison the sum forever.
   - No sharding per thread or CPU. It multiplies memory per series and complicates reads; the
     contended cost is measured (`bench/metrics`) and sharding can be added inside `Counter`
     later without changing the API.
2. **A registry of families with stable references.**
   - A family is one name with fixed label names; a series is one list of label values,
     created on first use. Families and series are never removed, so `Counter&` and the like
     stay valid as long as the registry. Hot paths look a series up once and keep the
     reference; `with()` locks and searches a `std::map`.
   - Families and series are kept sorted (`std::map`), so the exposition is stable without a
     sort per scrape.
   - `Registry` is an ordinary class (tests and consumers can make their own), and
     `default_registry()` is the process-wide one, never destroyed (the `Immortal` holder,
     moved from `log` to core for this).
3. **Malformed definitions are programming errors.** An invalid metric or label name, a
   conflicting re-registration, or the wrong number of label values is `DEGITX_CHECK`, not an
   `Error`: these come from code, and a `Result` at every registration site would only be
   unwrapped. Registering the same definition again returns the existing family, so modules
   can declare what they use without coordinating.
4. **Exposition escapes everything that comes from outside.** Label values and help text are
   escaped, and invalid UTF-8 becomes U+FFFD, so a label value cannot add lines or break the
   page (fuzz target `metrics`). Families without series are left out of the Prometheus text.
5. **The JSON snapshot uses `json::Writer`.** `metrics` now depends on `core` and `json`
   (ARCHITECTURE §5), instead of a second JSON string escaper.

## Consequences
- Label cardinality is the user's responsibility: every distinct value list lives forever.
  Ids, URLs and peer addresses must not be label values. Removal of series can be added later
  (it would have to invalidate references, so it needs a handle-based design).
- Not provided until a consumer needs it: callback gauges evaluated at scrape time, summaries
  (quantiles), OpenMetrics output with exemplars, process metrics (CPU, memory, open files).
- A histogram observation is a bucket search plus two atomic updates; the measured costs are
  in `docs/components/metrics.md`.
