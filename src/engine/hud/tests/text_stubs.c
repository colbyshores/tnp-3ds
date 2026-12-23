/*
 * text_stubs.c — link stubs shared by the HUD tests that pull in text.c.
 *
 * text.c's Text_FontLoad path calls the resource lane; none of the HUD tests
 * exercise font loading from disk (they build TextFont structs in memory), so the
 * two entry points text.c references are stubbed here instead of being repeated in
 * every test binary. Deliberately NOT including resource/resource.h: the stubs only
 * have to satisfy the linker, and matching resource_result here would tie the HUD
 * test link to the resource lane's types.
 *
 * Provenance: original.
 */
#include <stddef.h>

int  Resource_LoadFile(const char *name, void **out, size_t *len)
{ (void)name; (void)out; (void)len; return -1; }
void Resource_Free(void *buf) { (void)buf; }
