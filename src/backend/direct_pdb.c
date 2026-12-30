#include "direct_pdb.h"
#include "direct_internal.h"

#include <stdlib.h>
#include <string.h>

#define PDB_BLOCK_SIZE 4096u
#define PDB_NUM_STREAMS 10u

static const uint8_t MSF70_MAGIC[32] = {
    'M','i','c','r','o','s','o','f','t',' ','C','/','C','+','+',' ',
    'M','S','F',' ','7','.','0','0','\r','\n',0x1Au,'D','S',0,0,0
};

static uint64_t fnv1a_step(uint64_t h, const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0; i < len; i++) {
        h ^= (uint64_t)p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

void cz_pdb_compute_guid(
    const char *source_file,
    const uint8_t *text_bytes,
    size_t text_len,
    uint8_t out_guid[16]
) {
    uint64_t h1 = 14695981039346656037ULL;
    uint64_t h2 = 0x9E3779B97F4A7C15ULL;
    if (source_file) {
        size_t sl = strlen(source_file);
        h1 = fnv1a_step(h1, source_file, sl);
        h2 = fnv1a_step(h2 ^ 0x517CC1B727220A95ULL, source_file, sl);
    }
    if (text_bytes && text_len > 0) {
        h1 = fnv1a_step(h1, text_bytes, text_len);
        h2 = fnv1a_step(h2 ^ (uint64_t)text_len, text_bytes, text_len);
    }
    h1 ^= h1 >> 30; h1 *= 0xBF58476D1CE4E5B9ULL; h1 ^= h1 >> 27;
    h2 ^= h2 >> 31; h2 *= 0x94D049BB133111EBULL; h2 ^= h2 >> 29;
    for (int i = 0; i < 8; i++) {
        out_guid[i]      = (uint8_t)(h1 >> (i * 8));
        out_guid[8 + i]  = (uint8_t)(h2 >> (i * 8));
    }
    /* Stamp RFC-4122 v4 version/variant bits cleanly. */
    out_guid[7] = (uint8_t)((out_guid[7] & 0x0Fu) | 0x40u);
    out_guid[8] = (uint8_t)((out_guid[8] & 0x3Fu) | 0x80u);
}

static void pdb_align4(DirectBin *b) {
    while ((b->len & 3u) != 0u) db_u8(b, 0u);
}

static void pdb_build_tpi_empty(DirectBin *b) {
    db_u32(b, 20040203u); /* Version = V80 */
    db_u32(b, 56u);       /* HeaderSize */
    db_u32(b, 0x1000u);   /* TypeIndexBegin */
    db_u32(b, 0x1000u);   /* TypeIndexEnd */
    db_u32(b, 0u);        /* TypeRecordBytes */
    db_u16(b, 0xFFFFu);   /* HashStreamIndex */
    db_u16(b, 0xFFFFu);   /* HashAuxStreamIndex */
    db_u32(b, 4u);        /* HashKeySize */
    db_u32(b, 0x3FFFFu);  /* NumHashBuckets */
    db_u32(b, 0u); db_u32(b, 0u); /* HashValueBufferOffset/Length */
    db_u32(b, 0u); db_u32(b, 0u); /* IndexOffsetBufferOffset/Length */
    db_u32(b, 0u); db_u32(b, 0u); /* HashAdjBufferOffset/Length */
}

static void pdb_build_info_stream(DirectBin *b, const uint8_t guid[16], uint32_t age) {
    uint32_t sig = (uint32_t)guid[0] | ((uint32_t)guid[1] << 8) |
                   ((uint32_t)guid[2] << 16) | ((uint32_t)guid[3] << 24);
    db_u32(b, 20000404u); /* Version = VC70 */
    db_u32(b, sig);       /* Signature */
    db_u32(b, age);       /* Age */
    db_bytes(b, guid, 16u);
    /* Empty NamedStreamMap: string_buf_size=0, HashTable(size=0, cap=1, present=0, deleted=0, missing=0) */
    db_u32(b, 0u);
    db_u32(b, 0u);
    db_u32(b, 1u);
    db_u32(b, 0u);
    db_u32(b, 0u);
    db_u32(b, 0u);
    /* Feature signature: VC140 */
    db_u32(b, 20140508u);
}

static void pdb_push_sec_contrib(DirectBin *b, uint16_t isect, uint32_t off, uint32_t sz, uint32_t chars, uint16_t imod) {
    db_u16(b, isect);
    db_u16(b, 0u);       /* Padding1 */
    db_u32(b, off);
    db_u32(b, sz);
    db_u32(b, chars);
    db_u16(b, imod);
    db_u16(b, 0u);       /* Padding2 */
    db_u32(b, 0u);       /* DataCrc */
    db_u32(b, 0u);       /* RelocCrc */
}

static void pdb_build_sym_records(const IrModule *mod, const uint32_t *fn_offs, DirectBin *b) {
    for (uint32_t fi = 0; fi < mod->func_count; fi++) {
        const IrFunc *fn = &mod->funcs[fi];
        size_t nlen = (fn->name.data && fn->name.len > 0) ? fn->name.len : 0u;
        if (nlen == 0u) continue;
        if (nlen > 240u) nlen = 240u;
        /* Record body after u16 reclen: u16 rectype(2) + u32 flags(4) + u32 off(4) + u16 sec(2) + name + '\0' */
        size_t body = 2u + 4u + 4u + 2u + nlen + 1u;
        size_t pad = (4u - (body & 3u)) & 3u;
        uint16_t reclen = (uint16_t)(body + pad);
        db_u16(b, reclen);
        db_u16(b, 0x110Eu);     /* S_PUB32 */
        db_u32(b, 2u);          /* CV_PFLAG_FUNCTION */
        db_u32(b, fn_offs ? fn_offs[fi] : 0u);
        db_u16(b, 1u);          /* Section 1 (.text) */
        db_bytes(b, fn->name.data, nlen);
        db_u8(b, 0u);
        db_zeros(b, pad);
    }
}

static void pdb_build_mod_syms(
    const char *src_path,
    const CzPdbLine *lines,
    size_t line_count,
    uint32_t text_vsize,
    DirectBin *b,
    uint32_t *out_c13_size
) {
    db_u32(b, 4u); /* CV_SIGNATURE_C13 */
    size_t c13_start = b->len;

    /* 1. DEBUG_S_STRINGTABLE (0xF3): "\0<src_path>\0" */
    size_t slen = strlen(src_path);
    uint32_t st_len = (uint32_t)(1u + slen + 1u);
    db_u32(b, 0xF3u);
    db_u32(b, st_len);
    db_u8(b, 0u);
    db_bytes(b, src_path, slen + 1u);
    pdb_align4(b);

    /* 2. DEBUG_S_FILECHKSMS (0xF4): 1 file entry pointing at string offset 1 */
    db_u32(b, 0xF4u);
    db_u32(b, 8u);
    db_u32(b, 1u); /* FileNameOffset in DEBUG_S_STRINGTABLE */
    db_u8(b, 0u);  /* ChecksumSize = 0 */
    db_u8(b, 0u);  /* ChecksumKind = None */
    db_u16(b, 0u); /* Pad to 4B */

    /* 3. DEBUG_S_LINES (0xF2) */
    if (line_count > 0 && lines) {
        uint32_t nlines = (uint32_t)line_count;
        uint32_t blk_sz = 12u + 8u + nlines * 8u;
        db_u32(b, 0xF2u);
        db_u32(b, blk_sz);
        /* Header (12B): offCon, segCon, flags, cbCon */
        db_u32(b, 0u);
        db_u16(b, 1u);          /* .text section index */
        db_u16(b, 0u);          /* flags */
        db_u32(b, text_vsize);
        /* File block (8B): fileid(0), nLines, cbLineBlock */
        db_u32(b, 0u);          /* byte offset into DEBUG_S_FILECHKSMS */
        db_u32(b, nlines);
        db_u32(b, 12u + nlines * 8u);
        for (uint32_t i = 0; i < nlines; i++) {
            uint32_t line_word = 0x80000000u | (lines[i].line & 0x00FFFFFFu);
            db_u32(b, lines[i].text_off);
            db_u32(b, line_word);
        }
    }
    *out_c13_size = (uint32_t)(b->len - c13_start);
}

static void pdb_build_dbi(
    const char *src_path,
    uint32_t age,
    uint32_t text_vsize,
    uint32_t c13_size,
    DirectBin *b
) {
    DirectBin modinfo, sc, sm, fnames, optdbg;
    memset(&modinfo, 0, sizeof(modinfo));
    memset(&sc, 0, sizeof(sc));
    memset(&sm, 0, sizeof(sm));
    memset(&fnames, 0, sizeof(fnames));
    memset(&optdbg, 0, sizeof(optdbg));

    /* ModInfo (1 module: imod=0, symStream=8) */
    db_u32(&modinfo, 0u);                /* Unused1 */
    pdb_push_sec_contrib(&modinfo, 1u, 0u, text_vsize, 0x60000020u, 0u);
    db_u16(&modinfo, 0u);                /* Flags */
    db_u16(&modinfo, 8u);                /* ModuleSymStream */
    db_u32(&modinfo, 4u);                /* SymByteSize (CV_SIGNATURE_C13) */
    db_u32(&modinfo, 0u);                /* C11ByteSize */
    db_u32(&modinfo, c13_size);          /* C13ByteSize */
    db_u16(&modinfo, 1u);                /* SourceFileCount */
    db_u16(&modinfo, 0u);                /* Padding */
    db_u32(&modinfo, 0u);                /* Unused2 */
    db_u32(&modinfo, 0u);                /* SourceFileNameIndex */
    db_u32(&modinfo, 0u);                /* PdbFilePathNameIndex */
    db_bytes(&modinfo, src_path, strlen(src_path) + 1u);
    db_bytes(&modinfo, src_path, strlen(src_path) + 1u);
    pdb_align4(&modinfo);

    /* SectionContribution substream (Ver60 = 0xF12EBA2D) */
    db_u32(&sc, 0xF12EBA2Du);
    pdb_push_sec_contrib(&sc, 1u, 0u, text_vsize, 0x60000020u, 0u);

    /* SectionMap substream (1 logical section for .text) */
    db_u16(&sm, 1u); db_u16(&sm, 1u);
    db_u16(&sm, 0x010Du); /* Flags: read | exec | 32bit | selector */
    db_u16(&sm, 0u);      /* Ovl */
    db_u16(&sm, 0u);      /* Group */
    db_u16(&sm, 1u);      /* Frame */
    db_u16(&sm, 0xFFFFu); /* SectionName */
    db_u16(&sm, 0xFFFFu); /* ClassName */
    db_u32(&sm, 0u);      /* Offset */
    db_u32(&sm, text_vsize);

    /* FileInfo substream */
    db_u16(&fnames, 1u); /* NumModules */
    db_u16(&fnames, 1u); /* NumSourceFiles */
    db_u16(&fnames, 0u); /* ModIndices[0] */
    db_u16(&fnames, 1u); /* ModFileCounts[0] */
    db_u32(&fnames, 0u); /* FileNameOffsets[0] */
    db_bytes(&fnames, src_path, strlen(src_path) + 1u);
    pdb_align4(&fnames);

    /* OptionalDbgHeader: 11 uint16 entries; slot [5] = SectionHdr stream (9). */
    for (int i = 0; i < 11; i++) db_u16(&optdbg, (i == 5) ? 9u : 0xFFFFu);

    /* DBI Header (64B) */
    db_u32(b, 0xFFFFFFFFu);     /* VersionSignature */
    db_u32(b, 19990903u);       /* VersionHeader = V70 */
    db_u32(b, age);             /* Age */
    db_u16(b, 5u);              /* GlobalStreamIndex */
    db_u16(b, 0x8F00u);         /* BuildNumber */
    db_u16(b, 6u);              /* PublicStreamIndex */
    db_u16(b, 0u);              /* PdbDllVersion */
    db_u16(b, 7u);              /* SymRecordStream */
    db_u16(b, 0u);              /* PdbDllRbld */
    db_u32(b, (uint32_t)modinfo.len);
    db_u32(b, (uint32_t)sc.len);
    db_u32(b, (uint32_t)sm.len);
    db_u32(b, (uint32_t)fnames.len);
    db_u32(b, 0u);              /* TypeServerMapSize */
    db_u32(b, 0u);              /* MFCTypeServerIndex */
    db_u32(b, (uint32_t)optdbg.len);
    db_u32(b, 0u);              /* ECSubstreamSize */
    db_u16(b, 0u);              /* Flags */
    db_u16(b, 0x8664u);         /* Machine: AMD64 */
    db_u32(b, 0u);              /* Padding */

    db_bytes(b, modinfo.data, modinfo.len);
    db_bytes(b, sc.data, sc.len);
    db_bytes(b, sm.data, sm.len);
    db_bytes(b, fnames.data, fnames.len);
    db_bytes(b, optdbg.data, optdbg.len);

    direct_bin_destroy(&modinfo);
    direct_bin_destroy(&sc);
    direct_bin_destroy(&sm);
    direct_bin_destroy(&fnames);
    direct_bin_destroy(&optdbg);
}

static void pdb_build_gsi_empty(DirectBin *b) {
    db_u32(b, 0xFFFFFFFFu); /* VerSignature */
    db_u32(b, 0xF12F091Au); /* VerHdr = V70 */
    db_u32(b, 0u);          /* HrSize */
    db_u32(b, 0u);          /* NumBuckets */
}

static void pdb_build_publics(DirectBin *b) {
    /* PublicsStreamHeader (28B) */
    db_u32(b, 16u); /* SymHash = empty GSI header size */
    db_u32(b, 0u);  /* AddrMap */
    db_u32(b, 0u);  /* NumThunks */
    db_u32(b, 0u);  /* SizeOfThunk */
    db_u16(b, 0u);  /* ISectThunkTable */
    db_u16(b, 0u);  /* Padding */
    db_u32(b, 0u);  /* OffThunkTable */
    db_u32(b, 0u);  /* NumSections */
    pdb_build_gsi_empty(b);
}

static void pdb_build_section_hdrs(const CzPdbSectionHdr *sections, uint32_t count, DirectBin *b) {
    for (uint32_t i = 0; i < count; i++) {
        db_bytes(b, sections[i].name, 8u);
        db_u32(b, sections[i].virtual_size);
        db_u32(b, sections[i].virtual_address);
        db_u32(b, sections[i].raw_size);
        db_u32(b, sections[i].raw_ptr);
        db_zeros(b, 12u);
        db_u32(b, sections[i].characteristics);
    }
}

bool cz_pdb_build_msf70(
    const IrModule *mod,
    const uint8_t guid[16],
    uint32_t age,
    const uint32_t *fn_offs,
    const CzPdbLine *lines,
    size_t line_count,
    const CzPdbSectionHdr *sections,
    uint32_t section_count,
    uint32_t text_vsize,
    DirectBin *out_pdb
) {
    memset(out_pdb, 0, sizeof(*out_pdb));
    char src_path[260];
    if (mod && mod->source_file.data && mod->source_file.len > 0) {
        size_t sl = mod->source_file.len < 259u ? mod->source_file.len : 259u;
        memcpy(src_path, mod->source_file.data, sl);
        src_path[sl] = '\0';
    } else {
        memcpy(src_path, "main.cz", 8u);
    }

    DirectBin streams[PDB_NUM_STREAMS];
    memset(streams, 0, sizeof(streams));
    uint32_t c13_size = 0;
    pdb_build_info_stream(&streams[1], guid, age);
    pdb_build_tpi_empty(&streams[2]);
    pdb_build_tpi_empty(&streams[4]);
    pdb_build_gsi_empty(&streams[5]);
    pdb_build_publics(&streams[6]);
    pdb_build_sym_records(mod, fn_offs, &streams[7]);
    pdb_build_mod_syms(src_path, lines, line_count, text_vsize, &streams[8], &c13_size);
    pdb_build_section_hdrs(sections, section_count, &streams[9]);
    pdb_build_dbi(src_path, age, text_vsize, c13_size, &streams[3]);

    /* Allocate MSF blocks: 0=Super, 1=FPM1, 2=FPM2, 3.. = stream payloads, then Directory, then BlockMap. */
    uint32_t next_blk = 3u;
    DirectBin dir;
    memset(&dir, 0, sizeof(dir));
    db_u32(&dir, PDB_NUM_STREAMS);
    for (uint32_t s = 0; s < PDB_NUM_STREAMS; s++) {
        db_u32(&dir, (uint32_t)streams[s].len);
    }
    uint32_t stream_start[PDB_NUM_STREAMS];
    uint32_t stream_blks[PDB_NUM_STREAMS];
    for (uint32_t s = 0; s < PDB_NUM_STREAMS; s++) {
        stream_start[s] = next_blk;
        stream_blks[s] = (uint32_t)((streams[s].len + PDB_BLOCK_SIZE - 1u) / PDB_BLOCK_SIZE);
        for (uint32_t b = 0; b < stream_blks[s]; b++) db_u32(&dir, next_blk++);
    }
    uint32_t dir_bytes = (uint32_t)dir.len;
    uint32_t dir_blk_count = (dir_bytes + PDB_BLOCK_SIZE - 1u) / PDB_BLOCK_SIZE;
    uint32_t dir_start = next_blk;
    next_blk += dir_blk_count;
    uint32_t bmap_blk = next_blk++;
    uint32_t num_blocks = next_blk;

    if (dir_blk_count > (PDB_BLOCK_SIZE / 4u)) {
        for (uint32_t s = 0; s < PDB_NUM_STREAMS; s++) direct_bin_destroy(&streams[s]);
        direct_bin_destroy(&dir);
        return false;
    }

    /* Block 0: SuperBlock */
    db_bytes(out_pdb, MSF70_MAGIC, 32u);
    db_u32(out_pdb, PDB_BLOCK_SIZE);
    db_u32(out_pdb, 1u);             /* FreeBlockMapBlock */
    db_u32(out_pdb, num_blocks);
    db_u32(out_pdb, dir_bytes);
    db_u32(out_pdb, 0u);             /* Unknown */
    db_u32(out_pdb, bmap_blk);
    db_pad_to(out_pdb, PDB_BLOCK_SIZE);

    /* Block 1: Free Block Map (bit=0 allocated, bit=1 free) */
    uint8_t fpm1[PDB_BLOCK_SIZE];
    memset(fpm1, 0xFF, sizeof(fpm1));
    for (uint32_t b = 0; b < num_blocks && (b >> 3) < PDB_BLOCK_SIZE; b++) {
        fpm1[b >> 3] &= (uint8_t)(~(1u << (b & 7u)));
    }
    db_bytes(out_pdb, fpm1, PDB_BLOCK_SIZE);

    /* Block 2: Free Block Map 2 */
    uint8_t fpm2[PDB_BLOCK_SIZE];
    memset(fpm2, 0xFF, sizeof(fpm2));
    db_bytes(out_pdb, fpm2, PDB_BLOCK_SIZE);

    /* Stream payload blocks */
    for (uint32_t s = 0; s < PDB_NUM_STREAMS; s++) {
        if (streams[s].len == 0u) continue;
        (void)stream_start[s];
        db_bytes(out_pdb, streams[s].data, streams[s].len);
        db_pad_to(out_pdb, PDB_BLOCK_SIZE);
    }

    /* Stream Directory blocks */
    db_bytes(out_pdb, dir.data, dir.len);
    db_pad_to(out_pdb, PDB_BLOCK_SIZE);

    /* Block Map block */
    for (uint32_t b = 0; b < dir_blk_count; b++) db_u32(out_pdb, dir_start + b);
    db_pad_to(out_pdb, PDB_BLOCK_SIZE);

    bool ok = !out_pdb->oom && !dir.oom;
    for (uint32_t s = 0; s < PDB_NUM_STREAMS; s++) {
        if (streams[s].oom) ok = false;
        direct_bin_destroy(&streams[s]);
    }
    direct_bin_destroy(&dir);
    return ok;
}
