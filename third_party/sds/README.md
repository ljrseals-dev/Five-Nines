# Vendored SDS dependency

- Upstream: https://github.com/ljrseals-dev/sds-system
- Pinned upstream commit: 1be1025f9c20113d67097cd69449d773c33c2609 (SDS 0.2 merge)
- Imported files: `include/sds.h`, `src/sds.c`, and `LICENSE`.
- Local adapter: `include/ntk/sds_string.hpp` routes allocations and growth through NTK's tagged pool using allocate-copy-free reallocation.

The vendored C library remains a separately maintained upstream component. Update it deliberately by reviewing and pinning a later upstream commit; do not fetch code during builds.
