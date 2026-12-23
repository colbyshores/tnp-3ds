/*
 * huffman.c — see huffman.h. NET_HuffBuild 0x445d90, NET_HuffAssign 0x445d30,
 * NET_Encode 0x445f80, NET_Decode 0x445ee0 (netcode.md §3).
 *
 * Provenance: spec-derived (GPL v2 posture); the 256 frequencies are data read out of tnp.exe,
 * without which no packet of the game can be decoded.
 */
#include "huffman.h"

#include <string.h>

typedef struct {
    int32_t left;     /* node index +1, 0 = leaf */
    int32_t right;
    uint8_t value;
    float   weight;
} huff_node;

#define HUFF_NODES 512

static huff_node nodes[HUFF_NODES];
static int       roots[256];       /* live slot table during the build */
static int       node_count;
static int       root_index = -1;
static uint32_t  enc_code[256];
static int       enc_bits[256];
static int       built;

/* float bits dumped from VA 0x513ee0 (256 floats). */
static const uint32_t freq_bits[256] = {
    0x3eb12b07u, 0x3d06898au, 0x3d3c8379u, 0x3cb23faeu, 0x3c8a774du, 0x3bb02105u, 0x3b29717eu, 0x3aabaa93u,
    0x3b091136u, 0x3b15b3b1u, 0x3acf9de2u, 0x3aa270aeu, 0x3aa55438u, 0x3a963e1au, 0x3cccad6du, 0x3b9c81d6u,
    0x3cbc9ce9u, 0x3acf1902u, 0x3a89bb55u, 0x3b3be2c5u, 0x3aa5441du, 0x3ac131e4u, 0x3b2a58dau, 0x3a86d2c3u,
    0x3ace3989u, 0x3a8d6935u, 0x3a8cc41eu, 0x3a830a61u, 0x3a835f9bu, 0x3a8f47b1u, 0x3a87a220u, 0x3ac4400bu,
    0x3be062ecu, 0x3b109996u, 0x3a807c11u, 0x3a81110du, 0x3a8a20abu, 0x3a9b9fd9u, 0x3aa82d05u, 0x3b30ec9cu,
    0x3b2c99fcu, 0x3c421356u, 0x3a75bfe0u, 0x3a808170u, 0x3a810147u, 0x3d1907ceu, 0x3a805174u, 0x3a78f29bu,
    0x3a7f042du, 0x3a806c4cu, 0x3a8e1e10u, 0x3a8a55afu, 0x3a77b3d6u, 0x3a6fc3c8u, 0x3c54f65cu, 0x3abe2e79u,
    0x3b028581u, 0x3ae2bc22u, 0x3c0f308au, 0x3aaffd33u, 0x3a9a7084u, 0x3aa43f65u, 0x3aa1e111u, 0x3ae6d40au,
    0x3ba702f9u, 0x3bfb300du, 0x3c446b29u, 0x3d0ad665u, 0x3ca7422eu, 0x3abd799eu, 0x3b42468cu, 0x3a6c3b27u,
    0x3a6def5cu, 0x3a9b9fd9u, 0x3a7221c6u, 0x3a7062d4u, 0x3a9aa5deu, 0x3a5fadfbu, 0x3abd0483u, 0x3a5ee3fcu,
    0x3a9cb456u, 0x3a4b90b8u, 0x3a58e7e3u, 0x3a6142a6u, 0x3a57bdedu, 0x3a55b47du, 0x3a652a92u, 0x3a86132au,
    0x3b2dcbd6u, 0x3a79d214u, 0x3a771edbu, 0x3a54354cu, 0x3a5e4f00u, 0x3a5c05d0u, 0x3a565ef2u, 0x3a508264u,
    0x3a6aa728u, 0x3a573e6bu, 0x3a57e834u, 0x3a7bdb83u, 0x3a8737c2u, 0x3a6f0e96u, 0x3a571e34u, 0x3a540048u,
    0x3a5f83b4u, 0x3a676905u, 0x3a586861u, 0x3a632122u, 0x3a78fd57u, 0x3a5ad11cu, 0x3a689db9u, 0x3a722c83u,
    0x3a6c10e0u, 0x3a7f6ee1u, 0x3a66b3d4u, 0x3a848434u, 0x3a61ec6fu, 0x3a87fcb9u, 0x3a68dd7au, 0x3a738b7du,
    0x3a70edbeu, 0x3a6a7c35u, 0x3a5bfb13u, 0x3a6dd9e3u, 0x3a65df17u, 0x3ad62ef6u, 0x3a69e73au, 0x3abcba05u,
    0x3bebdf62u, 0x3ae7c8a7u, 0x3b9d2179u, 0x3a940f6cu, 0x3b0d5bc9u, 0x3a69fcb3u, 0x3a82f53du, 0x3a76fea5u,
    0x3a97f250u, 0x3a67893cu, 0x3a795d4fu, 0x3a819643u, 0x3a8a8b09u, 0x3a80b16bu, 0x3bd75f78u, 0x3aceee65u,
    0x3abb6b26u, 0x3a8980f3u, 0x3a88bbfcu, 0x3a6afbb7u, 0x3a7ce5efu, 0x3a7d453bu, 0x3a727700u, 0x3a6dc515u,
    0x3a76fea5u, 0x3a809bf2u, 0x3a75d4aeu, 0x3a6d1aa0u, 0x3a832a41u, 0x3a91567fu, 0x3a8334feu, 0x3a73f631u,
    0x3a9b357bu, 0x3a658a89u, 0x3a6b86a1u, 0x3a732c32u, 0x3a70ad52u, 0x3a6c85a5u, 0x3a7a8745u, 0x3a99412fu,
    0x3a9096e7u, 0x3a63eb21u, 0x3a6d9a22u, 0x3a606d3eu, 0x3a823046u, 0x3a740babu, 0x3a6f6e8du, 0x3a6a5cabu,
    0x3b40ef74u, 0x3a67be40u, 0x3a8c2f23u, 0x3a7848d2u, 0x3a950409u, 0x3a6fa391u, 0x3a74603au, 0x3a632122u,
    0x3a6f4e57u, 0x3a665f45u, 0x3a63eb21u, 0x3a5c6fd8u, 0x3a68487eu, 0x3a85390fu, 0x3aa82248u, 0x3a8469b2u,
    0x3ac5d460u, 0x3aeff36du, 0x3bc8951au, 0x3c7bfe33u, 0x3bd03171u, 0x3a610cf6u, 0x3a5d5a0eu, 0x3a6c656eu,
    0x3b8f3bddu, 0x3a8d33dbu, 0x3a7d453bu, 0x3a86782au, 0x3b53735au, 0x3a8e72f5u, 0x3a8672cbu, 0x3a9245bdu,
    0x3a840f19u, 0x3a73abb4u, 0x3a7a11d4u, 0x3a81d604u, 0x3aa45a3du, 0x3ab82d03u, 0x3a8737c2u, 0x3a79d214u,
    0x3a781322u, 0x3a72b6c1u, 0x3a7221c6u, 0x3a64359fu, 0x3a78934fu, 0x3aaa5b5eu, 0x3a7dfa6cu, 0x3a8b7a47u,
    0x3ae0cd35u, 0x3a8682e6u, 0x3a955943u, 0x3a88d6d4u, 0x3a8ebd73u, 0x3a8c0f42u, 0x3a9b2001u, 0x3a96787du,
    0x3a91e61cu, 0x3a834f80u, 0x3a914bc2u, 0x3a8d33dbu, 0x3b1183a1u, 0x3a87b744u, 0x3a820b08u, 0x3a716283u,
    0x3a8a0b31u, 0x3a8180c9u, 0x3a8a85aau, 0x3a83f497u, 0x3a7e24b4u, 0x3aabfa6fu, 0x3a8c3481u, 0x3a8071aau,
    0x3a99e646u, 0x3a8ac00du, 0x3b14b1a8u, 0x3ae415bfu, 0x3b2ba2b1u, 0x3b1220a9u, 0x3b25ee67u, 0x3b72970cu,
};

static float freq_of(int b)
{
    float f;
    memcpy(&f, &freq_bits[b], sizeof f);
    return f;
}

static void huff_assign(int idx, int depth, uint32_t code)
{
    const huff_node *n = &nodes[idx];

    while (n->left != 0) {
        huff_assign(n->left - 1, depth + 1, code * 2u);
        n = &nodes[n->right - 1];
        code = code * 2u | 1u;
        depth++;
    }
    enc_code[n->value] = code;
    enc_bits[n->value] = depth;
}

static void huff_build(void)
{
    int i, slot, merge;
    int32_t new_idx = 0;

    if (built)
        return;
    node_count = 0;
    for (i = 0; i < 256; i++) {
        nodes[i].left = 0;
        nodes[i].right = 0;
        nodes[i].value = (uint8_t)i;
        nodes[i].weight = freq_of(i);
        roots[i] = i + 1;             /* node index +1 */
        enc_bits[i] = 0;
        enc_code[i] = 0;
    }
    node_count = 256;
    for (merge = 0; merge < 255; merge++) {
        float f1 = 1e30f, f2 = 1e30f;
        int   second = -1, prev = -1;
        int   cur_best;

        for (slot = 0; slot < 256; slot++) {
            int idx;
            int tprev = prev;
            float tf2 = f1;

            if (roots[slot] == 0)
                continue;
            idx = roots[slot] - 1;
            if (f1 <= nodes[idx].weight) {
                if (nodes[idx].weight < f2) {
                    f2 = nodes[idx].weight;
                    second = slot;
                }
            } else {
                tprev = slot;
                second = prev;
                tf2 = nodes[idx].weight;
                f2 = f1;
            }
            f1 = tf2;
            prev = tprev;
        }
        cur_best = prev;
        if (cur_best < 0 || second < 0)
            break;
        new_idx = node_count++;
        nodes[new_idx].left  = roots[second];
        nodes[new_idx].right = roots[cur_best];
        nodes[new_idx].value = 0xff;
        nodes[new_idx].weight = nodes[nodes[new_idx].left - 1].weight +
                                nodes[nodes[new_idx].right - 1].weight;
        roots[cur_best] = new_idx + 1;
        roots[second] = 0;
    }
    root_index = (int)new_idx;
    if (nodes[root_index].left != 0) {
        huff_assign(nodes[root_index].left - 1, 1, 0);
        huff_assign(nodes[root_index].right - 1, 1, 1);
    } else {
        enc_code[nodes[root_index].value] = 0;
        enc_bits[nodes[root_index].value] = 0;
    }
    built = 1;
}

static void bit_set(uint8_t *buf, size_t bit, int value)
{
    uint8_t mask = (uint8_t)(1u << (bit & 7u));
    if (value)
        buf[bit >> 3] |= mask;
    else
        buf[bit >> 3] &= (uint8_t)~mask;
}

static int bit_test(const uint8_t *buf, size_t bit)
{
    return (buf[bit >> 3] & (uint8_t)(1u << (bit & 7u))) != 0;
}

int Huffman_Encode(const uint8_t *in, size_t inLen, uint8_t *out, size_t cap)
{
    size_t bits = 0, packedLen, storedLen, chosen;
    size_t i, bitpos = 0;

    if (out == NULL)
        return -1;
    if (inLen == 0) {
        if (cap < 1)
            return -1;
        out[0] = 0xff;                 /* retail: empty -> one stored byte */
        return 1;
    }
    if (in == NULL)
        return -1;
    huff_build();

    for (i = 0; i < inLen; i++)
        bits += (size_t)enc_bits[in[i]];
    packedLen = (bits + 7) / 8 + 1;
    storedLen = inLen + 1;
    chosen = (storedLen <= packedLen) ? storedLen : packedLen;
    if (chosen > cap)
        return -1;                     /* decide before writing anything */

    if (storedLen <= packedLen) {
        out[0] = 0xff;
        memcpy(out + 1, in, inLen);
        return (int)storedLen;
    }

    memset(out, 0, packedLen);
    for (i = 0; i < inLen; i++) {
        uint32_t code = enc_code[in[i]];
        int      n = enc_bits[in[i]];
        int      k;
        for (k = n - 1; k >= 0; k--)
            bit_set(out + 1, bitpos++, (int)((code >> k) & 1u));
    }
    out[0] = (uint8_t)((8u - (bitpos & 7u)) & 7u);
    return (int)packedLen;
}

int Huffman_Decode(const uint8_t *in, size_t inLen, uint8_t *out, size_t cap)
{
    size_t totalBits, bitpos = 0, outLen = 0;
    int    node;

    if (in == NULL || out == NULL || inLen == 0)
        return -1;
    if (in[0] == 0xff) {
        if (inLen - 1 > cap)
            return -1;
        memcpy(out, in + 1, inLen - 1);
        return (int)(inLen - 1);
    }
    huff_build();
    {
        long long total = (long long)inLen * 8 - (long long)in[0] - 8;
        if (total <= 0)
            return 0;                  /* no complete codeword (retail skips) */
        totalBits = (size_t)total;
    }
    node = root_index;
    while (bitpos < totalBits) {
        node = bit_test(in + 1, bitpos++) ? (int)(nodes[node].right - 1)
                                          : (int)(nodes[node].left - 1);
        if (node < 0 || node >= HUFF_NODES)
            return -1;
        if (nodes[node].left == 0) {
            if (outLen >= cap)
                return -1;
            out[outLen++] = nodes[node].value;
            node = root_index;
        }
    }
    return (int)outLen;
}
