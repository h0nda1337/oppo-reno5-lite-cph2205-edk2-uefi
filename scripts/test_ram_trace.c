/* SPDX-License-Identifier: BSD-2-Clause */
/* Exercise the actual filter with artificial kernel records on the host. */
#include "ram_trace.c"
#include <assert.h>

static void test_mtk_prefix(void)
{
    char *data = NULL;
    size_t size = 0;
    struct trace t = {0};
    FILE *out = open_memstream(&data, &size);
    assert(out);
    assert(!feed_record(&t, out, "6,2,4,-;-(0)[0:swapper/0]memblock_virt_alloc_try_nid_raw: 100663296 bytes align=0x1000 nid=0 from=0x40000000 max_addr=0x0 sparse_init_nid+0x1/0x2\n"));
    assert(!feed_record(&t, out, "6,3,4,-;-(0)[0:swapper/0]memblock_reserve: [0x1a0000000-0x1a5ffffff] memblock_virt_alloc_internal+0x1/0x2\n"));
    assert(!feed_record(&t, out, "6,4,6,-;.(1)[0:swapper/1]    memblock_free: [0x1-0x2] do_free\n"));
    assert(!feed_record(&t, out, "6,5,7,-;-(7)[1:swapper/0][SCP] scp_reserve_memory_ioremap is called, 0x20, 0x10\n"));
    assert(!feed_record(&t, out, "6,6,8,-;-(8)[0:bad]Memory: rejected\n"));
    assert(!feed_record(&t, out, "6,7,9,-;-(0)[0:broken\n]Memory: rejected\n"));
    assert(!feed_record(&t, out, "6,8,10,-;-(0)[0a:bad]Memory: rejected\n"));
    assert(!feed_record(&t, out, "6,9,11,-;!(0)[0:bad]Memory: rejected\n"));
    assert(!feed_record(&t, out, "6,10,12,-;-Memory: rejected\n"));
    assert(!feed_record(&t, out, "6,11,13,-;-(\n"));
    assert(!feed_record(&t, out, "6,12,14,-;-(0)[1:unrelated]task memblock_free: rejected\n"));
    assert(!feed_record(&t, out, "6,13,15,-;-(0)[0:swapper/0]Reserved memory: created CMA memory pool at 0x1a6000000, size 400 MiB\n"));
    assert(!fclose(out));
    assert(t.records == 12 && t.selected == 5 && size == t.bytes);
    assert(!strcmp(data,
        "2 memblock_virt_alloc_try_nid_raw: 100663296 bytes align=0x1000 nid=0 from=0x40000000 max_addr=0x0 sparse_init_nid\n"
        "3 memblock_reserve: [0x1a0000000-0x1a5ffffff] memblock_virt_alloc_internal\n"
        "4 memblock_free: [0x1-0x2] do_free\n"
        "5 [SCP] scp_reserve_memory_ioremap is called, 0x20, 0x10\n"
        "13 Reserved memory: created CMA memory pool at 0x1a6000000, size 400 MiB\n"));
    free(data);
}

int main(void)
{
    char *data = NULL;
    size_t size = 0;
    struct trace t = {0};
    FILE *out = open_memstream(&data, &size);
    assert(out && getpid() != 1 && collect_ram_trace(out) == -1);
    test_mtk_prefix();
    assert(!feed_record(&t, out, "6,0,123,-;private console output\n"));
    assert(!feed_record(&t, out, "14,1,124,-;memblock_reserve: user data\n"));
    assert(!feed_record(&t, out, "6,2,125,-; (7)[1:swapper/0]  memblock_reserve: [0x8-0x9] init+0x2/0xf\n SUBSYSTEM=test\n"));
    assert(!feed_record(&t, out, "5,3,126,-;[SCP] scp_reserve_memory_ioremap is called, 0x20, 0x10\n"));
    assert(!feed_record(&t, out, "7,4,128,-; (0)[1:foo][SCP] other text\n"));
    assert(!feed_record(&t, out, "7,5,130,-; (0)[1:foo]memory-ssmr: resource base=0x10, size=0x20\n SUBSYSTEM=x\n"));
    assert(!feed_record(&t, out, "7,6,132,-;not a match memblock_reserve: private\n"));
    assert(!feed_record(&t, out, "6,7,133,-;   memblock_free: [0x1-0x2] do_free\n"));
    assert(!fflush(out) && t.records == 8 && t.first == 0 && t.last == 7 && t.selected == 4);
    assert(size == t.bytes && !strcmp(data,
        "2 memblock_reserve: [0x8-0x9] init\n"
        "3 [SCP] scp_reserve_memory_ioremap is called, 0x20, 0x10\n"
        "5 memory-ssmr: resource base=0x10, size=0x20\n"
        "7 memblock_free: [0x1-0x2] do_free\n"));
    const char *const bad[] = {
        "6,9,1,-;Memory: missing sequence\n", "6,7,3,-;duplicate\n", "999,8,1,-;bad\n",
        "0,18446744073709551615,1,-;overflow\n", "-1,8,1,-;negative\n", "6,+8,1,-;plus\n",
        "6,8,1,;empty flags\n", "6,8,1,-;Memory: incomplete", "6,8,1,-", "6,8,xxx,-;time\n", ""
    };
    for (size_t i = 0; i < sizeof(bad)/sizeof(bad[0]); i++) {
        struct trace test = t;
        assert(feed_record(&test, out, bad[i]) == -1);
    }
    char long_record[800];
    snprintf(long_record, sizeof(long_record), "6,8,1,-;Memory: %0600d\n", 0);
    struct trace test = t;
    assert(feed_record(&test, out, long_record) == -1);
    test = t;
    test.bytes = RAM_TRACE_MAX - 64;
    assert(feed_record(&test, out, "6,8,1,-;Memory: limit\n") == -1);
    assert(!fclose(out));
    free(data);
    puts("RAM trace selection, sequence, truncation, privacy and size checks passed.");
    return 0;
}
