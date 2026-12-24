/* SPDX-License-Identifier: BSD-2-Clause */
/* The anonymous numbers below are model addresses. No callback dereferences them. */
#include "RamAudit.h"
#include <Guid/MemoryAllocationHob.h>
#include <Library/BaseMemoryLib.h>
#include <OppoRamPageLab.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

struct row { char kind; UINT32 stage, type; UINT64 base, end, attr; };
#include "ram-audit-fixture.inc"

EFI_GUID gOppoRamSweepPlanGuid = {1, 2, 3, {4}};
static EFI_GUID module = EFI_HOB_MEMORY_ALLOC_MODULE_GUID;
BOOLEAN EFIAPI CompareGuid(const GUID *a, const GUID *b) { return !memcmp(a, b, sizeof *a); }

static UINT64 hobs[4096];
static EFI_MEMORY_DESCRIPTOR map[6][300];
static UINTN counts[6], hlen;
static EFI_HOB_RESOURCE_DESCRIPTOR *resource;
static EFI_HOB_MEMORY_ALLOCATION *pin, *code;
static EFI_HOB_MEMORY_ALLOCATION_MODULE *alias;
static EFI_GCD_MEMORY_SPACE_DESCRIPTOR spaces[512];
static UINTN ng, nm, cursor, probes;
static struct row translations[256];
static UINT64 bad_page, bad_par;
static EFI_STATUS EFIAPI gcd(EFI_PHYSICAL_ADDRESS address, EFI_GCD_MEMORY_SPACE_DESCRIPTOR *out)
{
    for (UINTN i = 0; i < ng; ++i)
        if (spaces[i].BaseAddress <= address && address < spaces[i].BaseAddress + spaces[i].Length) {
            *out = spaces[i];
            return EFI_SUCCESS;
        }
    return EFI_NOT_FOUND;
}

static EFI_DXE_SERVICES dxe = {.GetMemorySpaceDescriptor = gcd};
static UINT64 read_par(UINT64 page)
{
    assert(page == 0x40000000ULL + probes * 4096);
    ++probes;
    if (page == bad_page) return bad_par;
    while (cursor < nm && translations[cursor].end <= page) ++cursor;
    assert(cursor < nm && translations[cursor].base <= page);
    UINT64 kind = translations[cursor].type;
    return kind == 256 ? 9 : (kind << 56) | page;
}

static void *hob(UINT16 type, UINT16 length)
{
    assert(hlen + length <= sizeof hobs);
    EFI_HOB_GENERIC_HEADER *h = (void *)((UINT8 *)hobs + hlen);
    h->HobType = type;
    h->HobLength = length;
    hlen += length;
    return h;
}

static void setup(void)
{
    hob(EFI_HOB_TYPE_HANDOFF, sizeof(EFI_HOB_HANDOFF_INFO_TABLE));
    for (UINTN i = 0; i < ARRAY_SIZE(rows); ++i) {
        const struct row *r = &rows[i];
        UINT64 bytes = r->end - r->base;
        switch (r->kind) {
        case 'H': {
            EFI_HOB_RESOURCE_DESCRIPTOR *h = hob(EFI_HOB_TYPE_RESOURCE_DESCRIPTOR, sizeof *h);
            h->PhysicalStart = r->base;
            h->ResourceLength = bytes;
            h->ResourceType = r->type;
            h->ResourceAttribute = r->attr;
            if (r->base == 0x40080000) resource = h;
            break;
        }
        case 'A': {
            UINT16 size = r->attr ? sizeof(*alias) : sizeof(*pin);
            EFI_HOB_MEMORY_ALLOCATION *h = hob(EFI_HOB_TYPE_MEMORY_ALLOCATION, size);
            h->AllocDescriptor.MemoryType = r->type;
            h->AllocDescriptor.MemoryBaseAddress = r->base;
            h->AllocDescriptor.MemoryLength = bytes;
            if (r->type == EfiLoaderData) {
                h->AllocDescriptor.Name = gOppoRamSweepPlanGuid;
                pin = h;
            } else if (r->attr) {
                h->AllocDescriptor.Name = module;
                alias = (void *)h;
                alias->EntryPoint = r->base + 4096;
            } else if (r->type == 3 && r->base >= 0x43000000) code = h;
            break;
        }
        case 'E':
            assert(r->stage <= 5 && counts[r->stage] < ARRAY_SIZE(map[0]));
            map[r->stage][counts[r->stage]++] = (EFI_MEMORY_DESCRIPTOR){
                .PhysicalStart = r->base, .NumberOfPages = bytes >> 12,
                .Type = r->type, .Attribute = r->attr
            };
            break;
        case 'G':
            assert(ng < ARRAY_SIZE(spaces));
            spaces[ng++] = (EFI_GCD_MEMORY_SPACE_DESCRIPTOR){
                .BaseAddress = r->base, .Length = bytes, .GcdMemoryType = r->type, .Capabilities = r->attr
            };
            break;
        case 'M':
            assert(nm < ARRAY_SIZE(translations));
            translations[nm++] = *r;
            break;
        default: assert(0);
        }
    }
    hob(EFI_HOB_TYPE_END_OF_HOB_LIST, sizeof(EFI_HOB_GENERIC_HEADER));
    assert(resource && code && pin && alias && final_log[0]);
}

static OPPO_AUDIT_STATE prior[6];
static unsigned negatives;

static void run(unsigned stage, OPPO_AUDIT_INPUT in, int valid)
{
    OPPO_AUDIT_STATE s = prior[stage];
    UINT64 at = 0;
    cursor = probes = 0;
    const char *error = OppoAuditSnapshot(&s, stage, &in, &at);
    if (!valid) {
        assert(error && s.Stage == MAX_UINT32);
        assert(OppoAuditSnapshot(&s, stage, &in, &at) && s.Stage == MAX_UINT32);
        ++negatives;
        return;
    }
    if (error) fprintf(stderr, "Stage %u failed %s at %llx\n", stage, error, (unsigned long long)at);
    assert(!error && s.Stage == stage && s.GcdRanges == ng && s.BeforeKiB == TEST_BEFORE);
    assert(probes == (stage == 1 || stage == 5 ? 1572864 : 0));
    if (stage < 5) prior[stage+1] = s;
    else assert(s.Pages == 3145728 && s.FinalKiB > s.BeforeKiB);
}

#define REJECT(STAGE, FIELD, VALUE) do { \
    __typeof__(FIELD) saved = (FIELD); (FIELD) = (VALUE); \
    run((STAGE), inputs[STAGE], 0); (FIELD) = saved; \
} while (0)

int main(void)
{
    OPPO_AUDIT_INPUT inputs[6];
    setup();
    for (unsigned i = 1; i <= 5; ++i) {
        inputs[i] = (OPPO_AUDIT_INPUT){map[i], counts[i] * sizeof(map[0][0]), sizeof(map[0][0]),
                                       (void *)hobs, (UINTN)hobs + hlen, &dxe, read_par};
        run(i, inputs[i], 1);
    }
    REJECT(2, prior[2].Stage, 2);
    REJECT(3, prior[3].Stage, 1);
    REJECT(2, inputs[2].Bytes, 0);
    REJECT(2, inputs[2].Stride, 0);
    REJECT(2, inputs[2].Stride, 41);
    REJECT(2, inputs[2].Bytes, SIZE_64KB + 1);
    REJECT(2, inputs[2].Map, NULL);
    REJECT(2, inputs[2].HobLimit, inputs[2].HobLimit - 1);
    REJECT(2, inputs[2].Hobs, NULL);
    REJECT(2, inputs[2].Dxe, NULL);
    REJECT(1, inputs[1].ReadPar, NULL);
    REJECT(2, resource->Header.HobLength, 0);
    REJECT(2, resource->ResourceAttribute, 0);
    REJECT(2, resource->ResourceLength, MAX_UINT64);
    REJECT(2, resource->ResourceLength, resource->ResourceLength - 4096);
    REJECT(2, pin->AllocDescriptor.Name.Data1, 0);
    REJECT(2, pin->AllocDescriptor.MemoryLength, 0);
    REJECT(2, code->AllocDescriptor.MemoryLength, 4096);
    REJECT(2, alias->EntryPoint, 0x40081000);
    REJECT(2, alias->Header.HobLength, sizeof(*pin));
    REJECT(2, alias->MemoryAllocationHeader.Name.Data1, 0);
    REJECT(2, prior[2].Runtime[0].Size, 4096);
    REJECT(2, prior[2].Runtime[0].Type, 0);
    REJECT(4, prior[4].Acpi, 0);
    REJECT(1, map[1][0].VirtualStart, 4096);
    REJECT(2, map[2][0].NumberOfPages, MAX_UINT64);
    REJECT(2, map[2][0].PhysicalStart, map[2][1].PhysicalStart);
    REJECT(2, map[2][0].PhysicalStart, 0x80000000);
    for (unsigned i = 1; i <= 5; ++i)
        for (UINTN j = 0; j < counts[i]; ++j) {
            EFI_MEMORY_DESCRIPTOR *d = &map[i][j];
            REJECT(i, d->Attribute, d->Attribute ^ EFI_MEMORY_WB);
            REJECT(i, d->Type, EfiACPIMemoryNVS);
            if (d->PhysicalStart <= OPPO_SLOT_BASE &&
                OPPO_SLOT_BASE < d->PhysicalStart + d->NumberOfPages * 4096)
                REJECT(i, d->Type, i == 5 ? EfiLoaderData : EfiConventionalMemory);
        }
    for (UINTN i = 0; i < ng; ++i) {
        REJECT(3, spaces[i].Capabilities, spaces[i].Capabilities ^ EFI_MEMORY_WB);
        REJECT(3, spaces[i].Attributes, EFI_MEMORY_RUNTIME);
        REJECT(3, spaces[i].Length, spaces[i].Length - 1);
    }
    for (UINTN i = 0; i < nm; ++i) {
        struct row *r = translations + i;
        bad_par = r->type == 256 ? 0 : 9;
        REJECT(1, bad_page, r->base);
        bad_par = r->type == 256 ? BIT9 | 9 : ((UINT64)r->type << 56) | r->end;
        REJECT(5, bad_page, r->end - 4096);
    }
    bad_par = 25; // access permission fault, not a translation fault
    REJECT(1, bad_page, 0x80000000);
    bad_par = (0xffULL << 56) | 0x76520000;
    REJECT(5, bad_page, 0x76520000);
    printf("Five stages, two complete AT sweeps, %u rejected changes\n", negatives);
    return 0;
}
