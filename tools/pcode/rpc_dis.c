/*
 * rpc_dis.c — disassemble services/routines of a compiled .RPC script object.
 *
 *   cc -Isrc/engine/pcode -Isrc/pal tools/pcode/rpc_dis.c \
 *      src/engine/pcode/{object,opcodes}.c src/pal/libpal.a <SDL libs> -lm -o rpc_dis
 *   ./rpc_dis SCRIPTS.RPC PlayerThink [more names...]     (name or 0xCODEADDR)
 *   ./rpc_dis SCRIPTS.RPC -callers primName               who calls a prim/routine
 *   ./rpc_dis SCRIPTS.RPC -all                            every service and routine
 *
 * Reads a user-supplied object; prints natural, prim, routine and string names.
 *
 * Provenance: original tool.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "object.h"
#include "opcodes.h"

static PcodeObject *O;
static uint32_t *starts; static uint32_t nstarts;

static int cmp(const void *a, const void *b)
{ uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b; return x < y ? -1 : x > y; }
static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static const char *addr_name(uint32_t a)
{
    uint32_t i;
    for (i = 0; i < O->routineCount; i++) if (O->routines[i].codeAddr == a) return O->routines[i].name;
    for (i = 0; i < O->serviceCount; i++) if (O->services[i].codeAddr == a) return O->services[i].name;
    return "?";
}
static uint32_t end_of(uint32_t a)
{ uint32_t i; for (i = 0; i < nstarts; i++) if (starts[i] > a) return starts[i];
  return (uint32_t)(O->codeSize + OBJECT_HEADER_SIZE); }

/* dis one routine; when want != NULL only report calls to that name */
static void dis(uint32_t addr, const char *want)
{
    uint32_t end = end_of(addr);
    size_t   pc = addr - OBJECT_HEADER_SIZE + 1, stop = end - OBJECT_HEADER_SIZE;
    if (!want) printf("== %s @0x%x locals=%u\n", addr_name(addr), addr, O->code[pc - 1]);
    while (pc < stop && pc < O->codeSize) {
        PcodeInstr in; size_t nx = 0; int k, nb;
        const char *op;
        if (Pcode_DecodeOne(O->code, O->codeSize, pc, &in) != 0) { if (!want) printf("  %06zx  ??\n", pc + OBJECT_HEADER_SIZE); break; }
        if (Pcode_ScanNext(O->code, O->codeSize, &in, &nx) != 0 || nx <= pc) nx = in.nextPc;
        op = Pcode_OpcodeName(in.opcode); if (!op) op = "?";
        nb = (int)(nx - pc - 1);
        if (in.opcode == 0x7b) {
            int32_t v = (int32_t)rd32(O->code + pc + 1);
            const char *n = v < 0 ? ((uint32_t)(-1 - v) < O->primCount ? O->prims[-1 - v].name : "?") : addr_name((uint32_t)v);
            if (want) { if (!strcasecmp(n, want)) printf("%s @0x%zx\n", addr_name(addr), pc + OBJECT_HEADER_SIZE); }
            else printf("  %06zx  %-8s %s%s\n", pc + OBJECT_HEADER_SIZE, "CALLD", v < 0 ? "prim:" : "", n);
        } else if (!want) {
            printf("  %06zx  %-8s", pc + OBJECT_HEADER_SIZE, op);
            if (in.opcode == 5) { unsigned s = O->code[pc+1] | O->code[pc+2] << 8; printf(" \"%s\"", Object_String(O, (int32_t)s) ? Object_String(O, (int32_t)s) : "?"); }
            else if (in.opcode == 4) { float f; memcpy(&f, O->code + pc + 1, 4); printf(" %g", f); }
            else if (in.opcode == 1) printf(" %d", (int8_t)O->code[pc+1]);
            else if (in.opcode == 2) printf(" %d", (int16_t)(O->code[pc+1] | O->code[pc+2] << 8));
            else if (in.opcode == 3) printf(" 0x%x", rd32(O->code + pc + 1));
            else if (in.opcode == 6) printf(" &%s", addr_name(rd32(O->code + pc + 1)));
            else if (in.opcode >= 0x70 && in.opcode <= 0x78 && nb == 2) printf(" ->%06zx", pc + 1 + (int16_t)(O->code[pc+1] | O->code[pc+2] << 8) + OBJECT_HEADER_SIZE);
            else if (in.opcode >= 0x82 && in.opcode <= 0x85) printf(" ->%06zx", pc + 1 + (int16_t)(O->code[pc+1] | O->code[pc+2] << 8) + OBJECT_HEADER_SIZE);
            else if (strstr(op, "_N") || strstr(op, "N_") || (nb == 1 && strchr(op, 'N') && O->code[pc+1] < O->natCount && op[strlen(op)-1]=='N')) printf(" nat:%s", O->code[pc+1] < O->natCount ? O->nats[O->code[pc+1]].name : "?");
            else for (k = 0; k < nb && k < 12; k++) printf(" %02x", O->code[pc + 1 + k]);
            printf("\n");
        }
        pc = nx;
    }
}

int main(int argc, char **argv)
{
    FILE *f; long n; void *b; ObjectWarnings w; uint32_t i, k = 0; int a;
    if (argc < 3 || !(f = fopen(argv[1], "rb"))) { fprintf(stderr, "usage: rpc_dis OBJ name... | -callers name | -all\n"); return 2; }
    fseek(f, 0, SEEK_END); n = ftell(f); rewind(f); b = malloc(n);
    if (fread(b, 1, n, f) != (size_t)n || Object_Load(b, n, &O, &w) != 0) return 1;
    starts = malloc(sizeof *starts * (O->serviceCount + O->routineCount));
    for (i = 0; i < O->serviceCount; i++) starts[k++] = O->services[i].codeAddr;
    for (i = 0; i < O->routineCount; i++) starts[k++] = O->routines[i].codeAddr;
    qsort(starts, k, sizeof *starts, cmp); nstarts = k;
    if (!strcmp(argv[2], "-all")) {
        for (i = 0; i < nstarts; i++) if ((!i || starts[i] != starts[i-1]) && starts[i] != 0xffffffffu) dis(starts[i], NULL);
        return 0;
    }
    if (!strcmp(argv[2], "-callers") && argc > 3) {
        for (i = 0; i < nstarts; i++) if ((!i || starts[i] != starts[i-1]) && starts[i] != 0xffffffffu) dis(starts[i], argv[3]);
        return 0;
    }
    for (a = 2; a < argc; a++) {
        uint32_t ad = !strncmp(argv[a], "0x", 2) ? (uint32_t)strtoul(argv[a], 0, 16) : 0;
        for (i = 0; !ad && i < O->serviceCount; i++) if (!strcasecmp(O->services[i].name, argv[a])) ad = O->services[i].codeAddr;
        for (i = 0; !ad && i < O->routineCount; i++) if (!strcasecmp(O->routines[i].name, argv[a])) ad = O->routines[i].codeAddr;
        if (ad) dis(ad, NULL); else printf("%s: not found\n", argv[a]);
    }
    return 0;
}
