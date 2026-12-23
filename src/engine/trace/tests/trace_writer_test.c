/*
 * trace_writer_test.c — prove the C `.tnptrace` writer emits bytes the Python
 * parity reader accepts. This is a TEST, so stdio is allowed here (the writer
 * core itself uses none).
 *
 * It writes two traces:
 *   /tmp/kilo/t.tnptrace   5 frames via Trace_Frame (mirrors the engine hook)
 *   /tmp/kilo/t2.tnptrace  explicit records with distinctive, float32-exact
 *                          values so field order/fidelity can be checked
 *
 * Validation is external: `python3 -m parity trace-info` on each file, plus a
 * TraceReader field dump (see the task report).
 *
 * Provenance: original.
 */
#include "trace.h"

#include <stdio.h>

int main(void)
{
    int tick;

    /* --- canonical trace: 5 frames, exactly what the engine hook emits --- */
    if (!Trace_Open("/tmp/kilo/t.tnptrace")) {
        fprintf(stderr, "Trace_Open(t) failed\n");
        return 1;
    }
    for (tick = 0; tick < 5; tick++)
        Trace_Frame(tick, (float)tick * 0.05f, 0.05f);
    Trace_Close();
    printf("wrote /tmp/kilo/t.tnptrace (5 frames)\n");

    /* --- fidelity trace: distinctive values, one META + one ENTITY ------- */
    if (!Trace_Open("/tmp/kilo/t2.tnptrace")) {
        fprintf(stderr, "Trace_Open(t2) failed\n");
        return 1;
    }
    Trace_Meta(7, 1.25f, 3, 12345, 2);
    /* every value below is exactly representable in binary32 */
    Trace_Entity(7, 99, 7u, -5, 0x0000000Fu, 42,
                 1.5f, -2.25f, 3.75f,
                 0.125f, 0.25f, 0.375f,
                 0.25f, 0.5f, 0.75f,
                 2.0f, 0.5f);
    Trace_Close();
    printf("wrote /tmp/kilo/t2.tnptrace (1 META + 1 ENTITY, ent=99)\n");

    return 0;
}
