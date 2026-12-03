# Changelog

## 2026-12-03 — 0.2.1

- Answers admin `describe` requests with name, version, kind and options.
- Reads the protocol request from stdin before applying; the info-provider
  output is unchanged.

## 2026-09-12
- Initial release: load average, uptime and memory usage parsed from
  read-only `/proc` preopens, in freestanding C (no wasi-libc).
