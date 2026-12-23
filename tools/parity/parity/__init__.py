"""Differential parity harness for the Take No Prisoners reimplementation.

Phase 3 slice 1: asset-load validation (executable now) plus the trace format,
reader/writer and comparator policy for replay parity (designed, engine-pending).

Reads only from a user-supplied asset path. Bundles no game content.

Provenance: original.
"""

__version__ = "0.1.0"

TRACE_MAGIC = b"TNPTRACE"
TRACE_FORMAT_MAJOR = 1
TRACE_FORMAT_MINOR = 0
