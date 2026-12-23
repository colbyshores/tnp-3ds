/*
 * clactors_test.c — unit tests for the CLACTORS render-object array.
 *
 * Pure (no PAL / no resource / no pack): exercises the pinned 0xb0 stride and
 * 512-slot indexing, zero-init, the slot<-entity Link/Unlink back-pointer, the
 * +0x24 model handle, and the +0x28 render-flag accessors (including the pinned
 * present bit and the audio 6-channel cap bit).
 *
 * Provenance: original.
 */
#include "clactors/clactors.h"

#include <stdio.h>

static int checks;
static int failures;

static void check(int ok, const char *what)
{
    checks++;
    if (ok) {
        printf("  ok    %s\n", what);
        return;
    }
    failures++;
    printf("  FAIL  %s\n", what);
}

int main(void)
{
    static ClactorsArray arr;   /* ~88 KB: static, never a stack temporary */
    int i;

    /* --- pinned geometry -------------------------------------------- */
    check(sizeof(ClactorsRecord) == 0xb0, "record stride is 0xb0");
    check(sizeof(ClactorsArray) == 0x16000, "array is 512 x 0xb0 = 0x16000");
    check(CLACTORS_MAX_SLOTS == 512, "512 slots");

    /* --- zero-init -------------------------------------------------- */
    Clactors_Init(&arr);
    check(Clactors_GetFlags(&arr, 0) == 0, "flags zero after init (slot 0)");
    check(Clactors_GetFlags(&arr, 511) == 0, "flags zero after init (slot 511)");
    check(Clactors_GetModelHandle(&arr, 7) == 0, "model handle zero after init");
    check(Clactors_GetEntity(&arr, 7) == 0, "entity index zero after init");
    check(Clactors_IsLinked(&arr, 7) == 0, "no slot present after init");
    {
        int all_zero = 1;
        for (i = 0; i < CLACTORS_MAX_SLOTS; i++)
            if (Clactors_GetFlags(&arr, i) != 0)
                all_zero = 0;
        check(all_zero, "every slot zero-initialised");
    }

    /* --- slot bounds ------------------------------------------------ */
    check(Clactors_At(&arr, -1) == NULL, "slot -1 is out of range");
    check(Clactors_At(&arr, 512) == NULL, "slot 512 is out of range");
    check(Clactors_At(&arr, 511) != NULL, "slot 511 is in range");
    check(Clactors_Link(&arr, 512, 3) == CLACTORS_ERR_ARG, "Link rejects slot 512");
    check(Clactors_SetFlags(&arr, -1, 1) == CLACTORS_ERR_ARG, "SetFlags rejects slot -1");
    check(Clactors_GetFlags(&arr, 999) == 0, "GetFlags on bad slot reads 0");
    check(Clactors_HasFlag(&arr, 999, 1) == 0, "HasFlag on bad slot is 0");

    /* --- Link / Unlink / GetEntity / IsLinked ----------------------- */
    check(Clactors_Link(&arr, 5, 42) == CLACTORS_OK, "Link slot 5 <- entity 42");
    check(Clactors_GetEntity(&arr, 5) == 42, "GetEntity reads back 42");
    check(Clactors_IsLinked(&arr, 5) == 1, "linked slot is present");
    check((Clactors_GetFlags(&arr, 5) & CLACTORS_FLAG_PRESENT) != 0,
          "Link sets the pinned present bit");
    check(Clactors_Unlink(&arr, 5) == CLACTORS_OK, "Unlink slot 5");
    check(Clactors_IsLinked(&arr, 5) == 0, "unlinked slot is not present");
    check((Clactors_GetFlags(&arr, 5) & CLACTORS_FLAG_PRESENT) == 0,
          "Unlink clears the present bit");
    /* Link with a negative entity index round-trips (int32 storage). */
    check(Clactors_Link(&arr, 9, -3) == CLACTORS_OK, "Link accepts a negative entity");
    check(Clactors_GetEntity(&arr, 9) == -3, "GetEntity round-trips a negative index");
    /* Linking twice overwrites the back-pointer and keeps present set. */
    Clactors_Link(&arr, 5, 100);
    check(Clactors_GetEntity(&arr, 5) == 100, "re-Link overwrites the entity index");
    check(Clactors_IsLinked(&arr, 5) == 1, "re-Link keeps present set");

    /* --- model handle (+0x24) --------------------------------------- */
    check(Clactors_SetModelHandle(&arr, 12, 0x1234) == CLACTORS_OK, "SetModelHandle ok");
    check(Clactors_GetModelHandle(&arr, 12) == 0x1234, "GetModelHandle reads back");
    check(Clactors_SetModelHandle(&arr, 12, -1) == CLACTORS_OK, "SetModelHandle negative");
    check(Clactors_GetModelHandle(&arr, 12) == -1, "model handle round-trips -1");
    /* model handle and flags live at distinct offsets (no aliasing). */
    Clactors_SetModelHandle(&arr, 20, 0xAAAA);
    Clactors_SetFlags(&arr, 20, 0x5555);
    check(Clactors_GetModelHandle(&arr, 20) == 0xAAAA, "model handle not aliased by flags");
    check(Clactors_GetFlags(&arr, 20) == 0x5555, "flags not aliased by model handle");

    /* --- render flags (+0x28) --------------------------------------- */
    Clactors_Init(&arr);
    check(Clactors_SetFlags(&arr, 3, 0xDEADBEEF) == CLACTORS_OK, "SetFlags ok");
    check(Clactors_GetFlags(&arr, 3) == 0xDEADBEEF, "GetFlags reads back");
    check(Clactors_OrFlags(&arr, 3, CLACTORS_FLAG_AUDIO_CAP6) == CLACTORS_OK, "OrFlags ok");
    check(Clactors_HasFlag(&arr, 3, CLACTORS_FLAG_AUDIO_CAP6) == 1,
          "OrFlags set the audio cap6 bit");
    check(Clactors_AndFlags(&arr, 3, 0xFFFFFFFFu) == CLACTORS_OK, "AndFlags all-ones ok");
    check(Clactors_GetFlags(&arr, 3) == (0xDEADBEEF | CLACTORS_FLAG_AUDIO_CAP6),
          "AndFlags all-ones is a no-op");
    check(Clactors_AndFlags(&arr, 3, ~CLACTORS_FLAG_AUDIO_CAP6) == CLACTORS_OK,
          "AndFlags clear one bit");
    check(Clactors_HasFlag(&arr, 3, CLACTORS_FLAG_AUDIO_CAP6) == 0,
          "AndFlags cleared the audio cap6 bit");

    /* the pinned bits are distinct and at the documented positions */
    check(CLACTORS_FLAG_PRESENT == 0x80000000u, "present bit is bit 31");
    check(CLACTORS_FLAG_AUDIO_CAP6 == 0x04000000u, "audio cap6 bit is bit 26");

    /* Link sets present without disturbing other flag bits (OrFlags semantics). */
    Clactors_Init(&arr);
    Clactors_SetFlags(&arr, 40, CLACTORS_FLAG_AUDIO_CAP6);
    Clactors_Link(&arr, 40, 7);
    check(Clactors_HasFlag(&arr, 40, CLACTORS_FLAG_AUDIO_CAP6) == 1,
          "Link preserves a pre-set cap6 bit");
    check(Clactors_HasFlag(&arr, 40, CLACTORS_FLAG_PRESENT) == 1,
          "Link adds the present bit");
    check(Clactors_GetEntity(&arr, 40) == 7, "Link stored the entity index");

    /* indexing independence: writing one slot does not touch a neighbour */
    Clactors_Init(&arr);
    Clactors_SetFlags(&arr, 100, 0x1);
    check(Clactors_GetFlags(&arr, 99) == 0 && Clactors_GetFlags(&arr, 101) == 0,
          "neighbour slots are independent (stride correct)");

    /* --- camera-record angles (+0x10 pitch, +0x0c yaw) ---------------- */
    Clactors_Init(&arr);
    check(CLACTORS_O_PITCH == 0x10u, "pitch field is at +0x10");
    check(CLACTORS_O_YAW == 0x0cu, "yaw field is at +0x0c");
    check(Clactors_GetAnglePitch(&arr, 0) == 0.0f, "pitch zero after init");
    check(Clactors_GetAngleYaw(&arr, 0) == 0.0f, "yaw zero after init");
    /* exact round-trip of the IEEE-754 bits (no lossy conversion) */
    check(Clactors_SetAnglePitch(&arr, 3, 0.436332313f) == CLACTORS_OK, "SetAnglePitch ok");
    check(Clactors_GetAnglePitch(&arr, 3) == 0.436332313f, "pitch round-trips exactly (25 deg)");
    check(Clactors_SetAngleYaw(&arr, 3, -1.5707963267948966f) == CLACTORS_OK, "SetAngleYaw ok");
    check(Clactors_GetAngleYaw(&arr, 3) == -1.5707963267948966f, "yaw round-trips exactly (-pi/2)");
    /* negative and zero angles round-trip */
    Clactors_SetAnglePitch(&arr, 4, -0.261799388f);
    check(Clactors_GetAnglePitch(&arr, 4) == -0.261799388f, "negative pitch round-trips");
    Clactors_SetAngleYaw(&arr, 4, 0.0f);
    check(Clactors_GetAngleYaw(&arr, 4) == 0.0f, "zero yaw round-trips");
    /* pitch and yaw live at distinct offsets (no aliasing) */
    Clactors_Init(&arr);
    Clactors_SetAnglePitch(&arr, 7, 1.0f);
    Clactors_SetAngleYaw(&arr, 7, 2.0f);
    check(Clactors_GetAnglePitch(&arr, 7) == 1.0f, "pitch not aliased by yaw");
    check(Clactors_GetAngleYaw(&arr, 7) == 2.0f, "yaw not aliased by pitch");
    /* angles do not alias the flags (+0x28) or model handle (+0x24) */
    Clactors_SetFlags(&arr, 7, 0xDEADBEEF);
    Clactors_SetModelHandle(&arr, 7, 0x1234);
    check(Clactors_GetAnglePitch(&arr, 7) == 1.0f, "pitch survives a flags write");
    check(Clactors_GetFlags(&arr, 7) == 0xDEADBEEF, "flags survive an angle write");
    /* bad slot: Set rejects, Get reads 0 */
    check(Clactors_SetAnglePitch(&arr, -1, 1.0f) == CLACTORS_ERR_ARG, "SetAnglePitch rejects slot -1");
    check(Clactors_SetAngleYaw(&arr, 512, 1.0f) == CLACTORS_ERR_ARG, "SetAngleYaw rejects slot 512");
    check(Clactors_GetAnglePitch(&arr, 999) == 0.0f, "GetAnglePitch on bad slot reads 0");
    check(Clactors_GetAngleYaw(&arr, 999) == 0.0f, "GetAngleYaw on bad slot reads 0");
    /* neighbour independence for the angle fields */
    Clactors_Init(&arr);
    Clactors_SetAnglePitch(&arr, 50, 0.5f);
    check(Clactors_GetAnglePitch(&arr, 49) == 0.0f && Clactors_GetAnglePitch(&arr, 51) == 0.0f,
          "angle writes do not touch neighbour slots");

    /* --- camera flag (+0x28 bit 30) and COPY_ONLY record selection ------ */
    check(CLACTORS_FLAG_CAMERA == 0x40000000u, "camera flag is bit 30");
    check(CLACTORS_FLAG_CAMERA != CLACTORS_FLAG_AUDIO_CAP6,
          "camera flag is distinct from the audio cap6 bit");
    /* empty array has no camera record */
    Clactors_Init(&arr);
    check(Clactors_FindCameraSlot(&arr) == -1, "no camera slot in a fresh array");
    check(Clactors_FindCameraSlot(NULL) == -1, "FindCameraSlot(NULL) is -1");
    /* present alone is not a camera record */
    Clactors_SetFlags(&arr, 4, CLACTORS_FLAG_PRESENT);
    check(Clactors_FindCameraSlot(&arr) == -1, "present-only slot is not a camera record");
    /* camera alone (not present) is not selected */
    Clactors_Init(&arr);
    Clactors_SetFlags(&arr, 4, CLACTORS_FLAG_CAMERA);
    check(Clactors_FindCameraSlot(&arr) == -1, "camera-only (not present) is not selected");
    /* present|camera is selected */
    Clactors_SetFlags(&arr, 4, CLACTORS_FLAG_PRESENT | CLACTORS_FLAG_CAMERA);
    check(Clactors_FindCameraSlot(&arr) == 4, "present|camera slot is selected");
    /* the scan returns the LOWEST such slot (retail walks low-to-high) */
    Clactors_Init(&arr);
    Clactors_SetFlags(&arr, 200, CLACTORS_FLAG_PRESENT | CLACTORS_FLAG_CAMERA);
    Clactors_SetFlags(&arr, 7,   CLACTORS_FLAG_PRESENT | CLACTORS_FLAG_CAMERA);
    check(Clactors_FindCameraSlot(&arr) == 7, "scan returns the lowest present|camera slot");
    /* a camera record can also carry other bits (e.g. the audio cap) and still match */
    Clactors_Init(&arr);
    Clactors_SetFlags(&arr, 11, CLACTORS_FLAG_PRESENT | CLACTORS_FLAG_CAMERA | CLACTORS_FLAG_AUDIO_CAP6);
    check(Clactors_FindCameraSlot(&arr) == 11, "camera record with extra flag bits still matches");

    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
