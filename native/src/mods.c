/* Mods, as people make them for Dolphin, read from the "mods" folder next to the game:

   - Texture packs: PNGs named as Dolphin names a texture, tex1_<w>x<h>[_m]_<hash>[_<palette hash>]_<format>.png
     (Dolphin's TextureInfo::CalculateTextureName: XXH64 of the texture's bytes, and of the part of its palette the
     texture uses), anywhere in the mod. Each replaces that texture when the game draws it, at the PNG's own size.
   - Riivolution disc mods: an .xml with <wiidisc>. Its <file> and <folder> patches replace files on the disc (the
     FST is rewritten so they can be any size); <memory> patches to data are written once the game is loaded. Each
     option takes its default choice, or its first one if it has none.
   - Plain disc mods: a "files" folder laid out like the disc's.
   - Gecko and Action Replay codes: Dolphin's GameSettings .ini ([Gecko] / [ActionReplay], with their _Enabled lists),
     a .txt of codes, or a .gct. Run once a field: memory writes and the if / endif codes around them.

   What a static recompilation can't take: anything that changes the game's program (Gecko C0/C2 assembly, writes into
   code, Riivolution memory patches to code), since the program is already translated. Those are counted and named in
   the report, and Recomp Hub offers Dolphin for a mod that needs them. Online, only texture packs apply: they change
   the picture and nothing else, so every PC's game stays the same. */
#define COBJMACROS
#include <windows.h>
#include <wincodec.h>
#include <direct.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "mods.h"

/* ---- XXH64, from its published specification ---- */
#define P1 0x9E3779B185EBCA87ull
#define P2 0xC2B2AE3D27D4EB4Full
#define P3 0x165667B19E3779F9ull
#define P4 0x85EBCA77C2B2AE63ull
#define P5 0x27D4EB2F165667C5ull
static u64 rotl(u64 x, int r) { return (x << r) | (x >> (64 - r)); }
static u64 rd64(const u8* p) { u64 v; memcpy(&v, p, 8); return v; }
static u32 rd32(const u8* p) { u32 v; memcpy(&v, p, 4); return v; }
static u64 round1(u64 acc, u64 in) { return rotl(acc + in * P2, 31) * P1; }
static u64 merge(u64 acc, u64 v) { return (acc ^ round1(0, v)) * P1 + P4; }

u64 mods_xxh64(const void* data, size_t len, u64 seed) {
    const u8* p = data;
    const u8* end = p + len;
    u64 h;
    if (len >= 32) {
        u64 v1 = seed + P1 + P2, v2 = seed + P2, v3 = seed, v4 = seed - P1;
        for (; p + 32 <= end; p += 32) {
            v1 = round1(v1, rd64(p));
            v2 = round1(v2, rd64(p + 8));
            v3 = round1(v3, rd64(p + 16));
            v4 = round1(v4, rd64(p + 24));
        }
        h = rotl(v1, 1) + rotl(v2, 7) + rotl(v3, 12) + rotl(v4, 18);
        h = merge(h, v1);
        h = merge(h, v2);
        h = merge(h, v3);
        h = merge(h, v4);
    } else {
        h = seed + P5;
    }
    h += (u64)len;
    for (; p + 8 <= end; p += 8) h = rotl(h ^ round1(0, rd64(p)), 27) * P1 + P4;
    if (p + 4 <= end) {
        h = rotl(h ^ ((u64)rd32(p) * P1), 23) * P2 + P3;
        p += 4;
    }
    for (; p < end; p++) h = rotl(h ^ (*p * P5), 11) * P1;
    h ^= h >> 33;
    h *= P2;
    h ^= h >> 29;
    h *= P3;
    h ^= h >> 32;
    return h;
}

/* ---- small helpers ---- */
static char* str_dup(const char* s) {
    size_t n = strlen(s) + 1;
    char* d = malloc(n);
    if (d) memcpy(d, s, n);
    return d;
}
static void lower(char* s) {
    for (; *s; s++) *s = (char)tolower((unsigned char)*s);
}
static void slashes(char* s) {
    for (; *s; s++)
        if (*s == '\\') *s = '/';
}
static int ends_with(const char* s, const char* tail) {
    size_t a = strlen(s), b = strlen(tail);
    return a >= b && !_stricmp(s + a - b, tail);
}
static const char* base_name(const char* path) {
    const char* s = strrchr(path, '/');
    return s ? s + 1 : path;
}
static int file_size(const char* path, u32* size) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &a) || (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return 0;
    *size = a.nFileSizeLow;
    return 1;
}
static char* read_text(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* t = n >= 0 ? malloc((size_t)n + 1) : NULL;
    if (t) {
        t[fread(t, 1, (size_t)n, f)] = 0;
    }
    fclose(f);
    return t;
}

/* Every file under dir (recursively), with its path relative to dir. */
typedef void (*FileFn)(const char* full, const char* relative, void* arg);
static void walk(const char* dir, const char* relative, FileFn fn, void* arg) {
    char pattern[1024];
    snprintf(pattern, sizeof pattern, "%s/%s*", dir, relative);
    WIN32_FIND_DATAA f;
    HANDLE h = FindFirstFileA(pattern, &f);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!strcmp(f.cFileName, ".") || !strcmp(f.cFileName, "..")) continue;
        char rel[1024], full[1024];
        snprintf(rel, sizeof rel, "%s%s", relative, f.cFileName);
        if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            strncat(rel, "/", sizeof rel - strlen(rel) - 1);
            walk(dir, rel, fn, arg);
        } else {
            snprintf(full, sizeof full, "%s/%s", dir, rel);
            fn(full, rel, arg);
        }
    } while (FindNextFileA(h, &f));
    FindClose(h);
}

/* ---- what was found ---- */
static char game[8] = "RSPE01";
static int loaded, online_only;
static struct { u32 from, to; } code_ranges[8];
static int code_range_count;
typedef struct { char *name, *mod; u32 textures, files, codes, patches, need_dolphin, other_game; } ModInfo;
static ModInfo mods[64];
static int mod_count;
static ModInfo* cur;

static int in_code(u32 address, u32 size) {
    u32 a = address & 0x3FFFFFFFu;
    if (!code_range_count) return 1; /* the program's sections unknown (main.dol unread): take nothing as safe */
    for (int i = 0; i < code_range_count; i++)
        if (a < code_ranges[i].to && a + size > code_ranges[i].from) return 1;
    return 0;
}
void mods_note_code(u32 address, u32 size) {
    if (code_range_count < 8 && size) {
        code_ranges[code_range_count].from = address & 0x3FFFFFFFu;
        code_ranges[code_range_count].to = (address & 0x3FFFFFFFu) + size;
        code_range_count++;
    }
}

/* ---- textures ---- */
typedef struct {
    char* key;  /* the name without .png, lower case */
    char* path;
    void* pixels; /* GX RGBA8, once loaded; (void*)1 if it couldn't be */
    u32 w, h, id;
} Texture;
static Texture* textures;
static u32 texture_count, texture_cap, *texture_index, index_size;
static u32 textures_used, textures_failed;
static int wildcard_tluts; /* some names have "$" for any palette */

static u32 str_hash(const char* s) {
    u32 h = 2166136261u;
    for (; *s; s++) h = (h ^ (u8)*s) * 16777619u;
    return h;
}
static void index_texture(u32 i) {
    u32 at = str_hash(textures[i].key) & (index_size - 1);
    while (texture_index[at]) at = (at + 1) & (index_size - 1);
    texture_index[at] = i + 1;
}
static Texture* find_texture(const char* key) {
    if (!index_size) return NULL;
    for (u32 at = str_hash(key) & (index_size - 1); texture_index[at]; at = (at + 1) & (index_size - 1))
        if (!strcmp(textures[texture_index[at] - 1].key, key)) return &textures[texture_index[at] - 1];
    return NULL;
}
static void add_texture(const char* full, const char* name) {
    char key[256];
    snprintf(key, sizeof key, "%s", name);
    lower(key);
    key[strlen(key) - 4] = 0; /* .png */
    char* mip = strstr(key, "_mip");
    if (mip) return; /* a smaller level of a mipmapped texture: the full size is enough */
    if (strstr(key, "_$_")) wildcard_tluts = 1;
    if (find_texture(key)) return; /* the first mod listed wins */
    if (texture_count == texture_cap) {
        texture_cap = texture_cap ? texture_cap * 2 : 1024;
        textures = realloc(textures, texture_cap * sizeof *textures);
    }
    if (texture_count * 2 >= index_size) { /* grow the index */
        index_size = index_size ? index_size * 2 : 4096;
        free(texture_index);
        texture_index = calloc(index_size, sizeof *texture_index);
        for (u32 i = 0; i < texture_count; i++) index_texture(i);
    }
    Texture* t = &textures[texture_count];
    memset(t, 0, sizeof *t);
    t->key = str_dup(key);
    t->path = str_dup(full);
    t->id = 0x7E000000u + texture_count;
    index_texture(texture_count++);
    cur->textures++;
}

int mods_have_textures(void) { return texture_count != 0; }

/* Pictures through Windows' own codecs (WIC): PNG and the rest it knows. */
static IWICImagingFactory* wic(void) {
    static IWICImagingFactory* factory;
    static int tried;
    if (factory || tried) return factory;
    tried = 1;
    CoInitializeEx(NULL, COINIT_MULTITHREADED); /* already set up on this thread is fine */
    static const GUID clsid = {0xcacaf262, 0x9370, 0x4615, {0xa1, 0x3b, 0x9f, 0x55, 0x39, 0xda, 0x4c, 0x0a}};
    static const GUID iid = {0xec5ec8a9, 0xc395, 0x4314, {0x9c, 0x77, 0x54, 0xd7, 0xa9, 0x35, 0xff, 0x70}};
    if (FAILED(CoCreateInstance(&clsid, NULL, CLSCTX_INPROC_SERVER, &iid, (void**)&factory))) factory = NULL;
    return factory;
}
static const GUID kRGBA = {0xf5c7ad2d, 0x6a8d, 0x43dd, {0xa7, 0xa8, 0xa2, 0x99, 0x35, 0x26, 0x1a, 0xe9}}; /* 32bppRGBA */

static u8* load_rgba(const char* path, u32* w, u32* h) {
    IWICImagingFactory* f = wic();
    if (!f) return NULL;
    wchar_t wide[1024];
    MultiByteToWideChar(CP_ACP, 0, path, -1, wide, 1024);
    IWICBitmapDecoder* dec = NULL;
    IWICBitmapFrameDecode* frame = NULL;
    IWICFormatConverter* conv = NULL;
    u8* px = NULL;
    if (SUCCEEDED(IWICImagingFactory_CreateDecoderFromFilename(f, wide, NULL, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) &&
        SUCCEEDED(IWICBitmapDecoder_GetFrame(dec, 0, &frame)) && SUCCEEDED(IWICImagingFactory_CreateFormatConverter(f, &conv)) &&
        SUCCEEDED(IWICFormatConverter_Initialize(conv, (IWICBitmapSource*)frame, &kRGBA, WICBitmapDitherTypeNone, NULL, 0,
                                                 WICBitmapPaletteTypeCustom))) {
        UINT ww, hh;
        IWICBitmapSource_GetSize((IWICBitmapSource*)conv, &ww, &hh);
        px = ww && hh && ww <= 8192 && hh <= 8192 ? malloc((size_t)ww * hh * 4) : NULL;
        if (px && FAILED(IWICBitmapSource_CopyPixels((IWICBitmapSource*)conv, NULL, ww * 4, ww * hh * 4, px))) {
            free(px);
            px = NULL;
        }
        *w = ww;
        *h = hh;
    }
    if (conv) IWICFormatConverter_Release(conv);
    if (frame) IWICBitmapFrameDecode_Release(frame);
    if (dec) IWICBitmapDecoder_Release(dec);
    return px;
}

static int save_png(const char* path, const u8* rgba, u32 w, u32 h) {
    IWICImagingFactory* f = wic();
    if (!f) return 0;
    static const GUID png = {0x1b7cfaf4, 0x713f, 0x473c, {0xbb, 0xcd, 0x61, 0x37, 0x42, 0x5f, 0xae, 0xaf}};
    wchar_t wide[1024];
    MultiByteToWideChar(CP_ACP, 0, path, -1, wide, 1024);
    IWICStream* stream = NULL;
    IWICBitmapEncoder* enc = NULL;
    IWICBitmapFrameEncode* frame = NULL;
    int ok = 0;
    if (SUCCEEDED(IWICImagingFactory_CreateStream(f, &stream)) &&
        SUCCEEDED(IWICStream_InitializeFromFilename(stream, wide, GENERIC_WRITE)) &&
        SUCCEEDED(IWICImagingFactory_CreateEncoder(f, &png, NULL, &enc)) &&
        SUCCEEDED(IWICBitmapEncoder_Initialize(enc, (IStream*)stream, WICBitmapEncoderNoCache)) &&
        SUCCEEDED(IWICBitmapEncoder_CreateNewFrame(enc, &frame, NULL)) && SUCCEEDED(IWICBitmapFrameEncode_Initialize(frame, NULL))) {
        /* The PNG encoder takes blue-green-red-alpha, not red first. */
        static const GUID kBGRA = {0x6fddc324, 0x4e03, 0x4bfe, {0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x0f}};
        WICPixelFormatGUID fmt = kBGRA;
        IWICBitmapFrameEncode_SetSize(frame, w, h);
        IWICBitmapFrameEncode_SetPixelFormat(frame, &fmt);
        u8* bgra = malloc((size_t)w * h * 4);
        if (bgra && !memcmp(&fmt, &kBGRA, sizeof fmt)) {
            for (size_t i = 0; i < (size_t)w * h; i++) {
                bgra[i * 4] = rgba[i * 4 + 2];
                bgra[i * 4 + 1] = rgba[i * 4 + 1];
                bgra[i * 4 + 2] = rgba[i * 4];
                bgra[i * 4 + 3] = rgba[i * 4 + 3];
            }
            ok = SUCCEEDED(IWICBitmapFrameEncode_WritePixels(frame, h, w * 4, w * h * 4, bgra)) &&
                 SUCCEEDED(IWICBitmapFrameEncode_Commit(frame)) && SUCCEEDED(IWICBitmapEncoder_Commit(enc));
        }
        free(bgra);
    }
    if (frame) IWICBitmapFrameEncode_Release(frame);
    if (enc) IWICBitmapEncoder_Release(enc);
    if (stream) IWICStream_Release(stream);
    return ok;
}

/* RGBA rows to the GX RGBA8 layout: 4x4 tiles, each 16 alpha-red pairs then 16 green-blue pairs. Sizes round up to 4
   (the edge repeats). */
static void* to_gx_rgba8(const u8* rgba, u32 w, u32 h, u32* out_w, u32* out_h) {
    u32 W = (w + 3) & ~3u, H = (h + 3) & ~3u;
    u8* out = malloc((size_t)W * H * 4);
    if (!out) return NULL;
    u8* o = out;
    for (u32 by = 0; by < H; by += 4)
        for (u32 bx = 0; bx < W; bx += 4) {
            for (u32 i = 0; i < 16; i++) {
                u32 x = bx + (i & 3), y = by + (i >> 2);
                const u8* p = rgba + ((size_t)(y < h ? y : h - 1) * w + (x < w ? x : w - 1)) * 4;
                o[i * 2] = p[3];
                o[i * 2 + 1] = p[0];
                o[32 + i * 2] = p[1];
                o[32 + i * 2 + 1] = p[2];
            }
            o += 64;
        }
    *out_w = W;
    *out_h = H;
    return out;
}

/* Dolphin's name for a texture. Palettes: only the entries the texture uses count, from the lowest to the highest
   index in it (Dolphin's own C14X2 scan reads single bytes, which this copies so the names agree). */
static void texture_name(char* out, size_t cap, const u8* tex, u32 size, const u8* tlut, u32 palette_bytes, u32 width,
                         u32 height, u32 format, int mipmaps, int wildcard) {
    u64 th = mods_xxh64(tex, size, 0);
    char tl[24] = "";
    if (tlut && palette_bytes) {
        u32 lo = 0xFFFF, hi = 0;
        if (palette_bytes == 32) {
            for (u32 i = 0; i < size; i++) {
                u32 a = tex[i] & 15, b = tex[i] >> 4;
                lo = a < lo ? a : lo; lo = b < lo ? b : lo;
                hi = a > hi ? a : hi; hi = b > hi ? b : hi;
            }
        } else if (palette_bytes == 512) {
            for (u32 i = 0; i < size; i++) { lo = tex[i] < lo ? tex[i] : lo; hi = tex[i] > hi ? tex[i] : hi; }
        } else {
            for (u32 i = 0; i < size; i += 2) {
                u32 v = ((u32)tex[i] << 8) & 0x3FFF;
                lo = v < lo ? v : lo; hi = v > hi ? v : hi;
            }
        }
        if (wildcard) snprintf(tl, sizeof tl, "_$");
        else snprintf(tl, sizeof tl, "_%016llx", (unsigned long long)mods_xxh64(tlut + 2 * lo, 2 * (hi + 1 - lo), 0));
    }
    snprintf(out, cap, "tex1_%ux%u%s_%016llx%s_%u", width, height, mipmaps ? "_m" : "", (unsigned long long)th, tl, format);
}

const void* mods_texture(const u8* tex, u32 size, const u8* tlut, u32 palette_bytes, u32 width, u32 height, u32 format,
                         int mipmaps, u32* w, u32* h, u32* id) {
    char key[128];
    texture_name(key, sizeof key, tex, size, tlut, palette_bytes, width, height, format, mipmaps, 0);
    Texture* t = find_texture(key);
    if (!t && tlut && wildcard_tluts) {
        texture_name(key, sizeof key, tex, size, tlut, palette_bytes, width, height, format, mipmaps, 1);
        t = find_texture(key);
    }
    if (!t) return NULL;
    if (!t->pixels) {
        u32 iw, ih;
        u8* rgba = load_rgba(t->path, &iw, &ih);
        t->pixels = rgba ? to_gx_rgba8(rgba, iw, ih, &t->w, &t->h) : NULL;
        free(rgba);
        if (!t->pixels) {
            t->pixels = (void*)1;
            textures_failed++;
            fprintf(report, "Mods: couldn't read the texture %s\n", t->path);
        } else {
            textures_used++;
        }
    }
    if (t->pixels == (void*)1) return NULL;
    *w = t->w;
    *h = t->h;
    *id = t->id;
    return t->pixels;
}

static char dump_folder[600];
static u64* dumped;
static u32 dumped_count, dumped_cap;
void mods_dump_textures(const char* folder) {
    snprintf(dump_folder, sizeof dump_folder, "%s", folder);
    _mkdir(folder);
}
int mods_dumping(void) { return dump_folder[0] != 0; }
void mods_dump(const u8* tex, u32 size, const u8* tlut, u32 palette_bytes, u32 width, u32 height, u32 format, int mipmaps,
               const u8* rgba) {
    char name[128], path[800];
    texture_name(name, sizeof name, tex, size, tlut, palette_bytes, width, height, format, mipmaps, 0);
    u64 key = mods_xxh64(name, strlen(name), 0);
    for (u32 i = 0; i < dumped_count; i++)
        if (dumped[i] == key) return;
    if (dumped_count == dumped_cap) {
        dumped_cap = dumped_cap ? dumped_cap * 2 : 1024;
        dumped = realloc(dumped, dumped_cap * sizeof *dumped);
    }
    dumped[dumped_count++] = key;
    snprintf(path, sizeof path, "%s/%s.png", dump_folder, name);
    save_png(path, rgba, width, height);
}

/* ---- disc files ---- */
typedef struct { char *disc, *full; u32 size; int by_name; } DiscFile;
static DiscFile* disc_files;
static u32 disc_file_count, disc_file_cap, files_used;

static void add_disc_file(const char* disc, const char* full, int by_name) {
    u32 size;
    if (!file_size(full, &size)) {
        fprintf(report, "Mods: %s: %s isn't there\n", cur->name, full);
        return;
    }
    /* A program file (a REL module, a DOL...) was translated when the game was built: a new one would load code
       that isn't there. */
    static const char* const programs[] = {".rel", ".dol", ".elf", ".rso", ".sel", ".alf"};
    char low[300];
    snprintf(low, sizeof low, "%s", base_name(disc));
    lower(low);
    for (int i = 0; i < 6; i++) { /* menu.rel, or packed as menu.rel.lz */
        const char* at = strstr(low, programs[i]);
        if (at && (!at[4] || at[4] == '.')) {
            fprintf(report, "Mods: %s: %s is part of the game's program: needs Dolphin\n", cur->name, base_name(disc));
            cur->need_dolphin++;
            return;
        }
    }
    char key[600];
    if (by_name) snprintf(key, sizeof key, "%s", base_name(disc));
    else snprintf(key, sizeof key, "files/%s", disc[0] == '/' ? disc + 1 : disc);
    slashes(key);
    lower(key);
    for (u32 i = 0; i < disc_file_count; i++)
        if (!strcmp(disc_files[i].disc, key) && disc_files[i].by_name == by_name) return; /* the first mod wins */
    if (disc_file_count == disc_file_cap) {
        disc_file_cap = disc_file_cap ? disc_file_cap * 2 : 64;
        disc_files = realloc(disc_files, disc_file_cap * sizeof *disc_files);
    }
    disc_files[disc_file_count].disc = str_dup(key);
    disc_files[disc_file_count].full = str_dup(full);
    disc_files[disc_file_count].size = size;
    disc_files[disc_file_count].by_name = by_name;
    disc_file_count++;
    cur->files++;
}

const char* mods_disc_file(const char* path, u32* size) {
    char key[600];
    snprintf(key, sizeof key, "%s", path);
    slashes(key);
    lower(key);
    for (int pass = 0; pass < 2; pass++)
        for (u32 i = 0; i < disc_file_count; i++) {
            DiscFile* f = &disc_files[i];
            if (f->by_name != pass || strcmp(f->disc, pass ? base_name(key) : key)) continue;
            *size = f->size;
            files_used++;
            fprintf(report, "Mods: disc file %s from %s\n", path, f->full);
            return f->full;
        }
    return NULL;
}

/* A plain "files" folder: everything in it replaces the same path on the disc. */
typedef struct { const char* disc_prefix; int by_name; } FolderArg;
static void folder_file(const char* full, const char* rel, void* arg) {
    const FolderArg* a = arg;
    char disc[700];
    if (a->by_name) snprintf(disc, sizeof disc, "%s", rel);
    else snprintf(disc, sizeof disc, "%s%s%s", a->disc_prefix, a->disc_prefix[0] ? "/" : "", rel);
    add_disc_file(disc, full, a->by_name);
}

/* ---- memory patches and codes ---- */
typedef struct { u32 address, size; u8 *value, *original; } MemPatch;
static MemPatch* patches;
static u32 patch_count, patch_cap, patches_applied;

typedef struct { char* name; u32 (*lines)[2]; u32 count; } Code;
static Code* codes;
static u32 code_count, code_cap;

static int hex_bytes(const char* s, u8** out) {
    u32 n = 0, cap = (u32)strlen(s) / 2 + 1;
    u8* b = malloc(cap);
    if (!b) return 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    while (isxdigit((unsigned char)s[0]) && isxdigit((unsigned char)s[1])) {
        char t[3] = {s[0], s[1], 0};
        b[n++] = (u8)strtoul(t, NULL, 16);
        s += 2;
    }
    *out = b;
    return (int)n;
}

/* Can the recomp run this code? Only memory writes outside the program, and the ifs and terminators around them. */
static const char* code_problem(const Code* c) {
    for (u32 i = 0; i < c->count; i++) {
        u32 w0 = c->lines[i][0], w1 = c->lines[i][1], type = (w0 >> 24) & 0xEE;
        u32 address = 0x80000000u | (w0 & 0x01FFFFFFu);
        switch (type) {
        case 0x00: case 0x02: case 0x04:
            if ((w0 >> 24) & 0x10) return "it writes through the pointer register";
            if (in_code(address, type == 0x04 ? 4 : 1)) return "it changes the game's program";
            break;
        case 0x06: {
            if (in_code(address, w1)) return "it changes the game's program";
            i += (w1 + 7) / 8; /* the string's own lines */
            break;
        }
        case 0x20: case 0x22: case 0x24: case 0x26: case 0x28: case 0x2A: case 0x2C: case 0x2E:
            if ((w0 >> 24) & 0x10) return "it reads through the pointer register";
            break;
        case 0xE0: case 0xE2: case 0xF0:
            break;
        case 0xC0: case 0xC2: case 0xC4: case 0xC6:
            return "it adds assembly to the game's program";
        default:
            return "it uses a code type the recomp doesn't run";
        }
    }
    return NULL;
}

static void add_code(const char* name, u32 (*lines)[2], u32 count) {
    if (!count) return;
    Code c = {str_dup(name), malloc(count * sizeof *lines), count};
    memcpy(c.lines, lines, count * sizeof *lines);
    const char* problem = code_problem(&c);
    if (problem) {
        fprintf(report, "Mods: %s: the code \"%s\" needs Dolphin: %s\n", cur->name, name, problem);
        cur->need_dolphin++;
        free(c.lines);
        free(c.name);
        return;
    }
    if (code_count == code_cap) {
        code_cap = code_cap ? code_cap * 2 : 32;
        codes = realloc(codes, code_cap * sizeof *codes);
    }
    codes[code_count++] = c;
    cur->codes++;
}

/* Codes as text: "$Name" lines start a code, "XXXXXXXX YYYYYYYY" lines are its words. In a Dolphin .ini only the
   sections given are read, and only codes listed in the matching _Enabled section, if it has one, are taken. */
static void parse_codes(char* text, int ini) {
    static const char* sections[] = {"[Gecko]", "[ActionReplay]"};
    for (int s = 0; s < (ini ? 2 : 1); s++) {
        const char* sec = ini ? strstr(text, sections[s]) : text;
        if (!sec) continue;
        char enabled_name[32];
        snprintf(enabled_name, sizeof enabled_name, "%.*s_Enabled]", (int)strlen(sections[s]) - 1, sections[s]);
        const char* en = ini ? strstr(text, enabled_name) : NULL;
        char name[200] = "code";
        u32 (*lines)[2] = malloc(4096 * sizeof *lines);
        u32 n = 0;
        int take = 1;
        const char* p = ini ? strchr(sec, '\n') : sec;
        while (p && *p) {
            if (*p == '\n') p++;
            const char* eol = strchr(p, '\n');
            size_t len = eol ? (size_t)(eol - p) : strlen(p);
            char line[300];
            snprintf(line, sizeof line, "%.*s", (int)(len < 299 ? len : 299), p);
            char* cr = strchr(line, '\r');
            if (cr) *cr = 0;
            p = eol;
            if (ini && line[0] == '[') break;
            if (line[0] == '$') {
                if (take) add_code(name, lines, n);
                n = 0;
                snprintf(name, sizeof name, "%s", line + 1);
                char* tag = strchr(name, '[');
                if (tag) *tag = 0;
                for (size_t k = strlen(name); k && name[k - 1] == ' '; k--) name[k - 1] = 0;
                take = 1;
                if (en) { /* listed under _Enabled? Dolphin lists the name without the [author] part */
                    const char* end = strstr(en + 1, "\n[");
                    char want[220];
                    snprintf(want, sizeof want, "$%s", name);
                    take = 0;
                    for (const char* hit = strstr(en, want); hit && (!end || hit < end); hit = strstr(hit + 1, want)) {
                        char after = hit[strlen(want)];
                        if (after == '\r' || after == '\n' || after == 0 || after == ' ') take = 1;
                    }
                }
                continue;
            }
            unsigned a, b;
            if (sscanf(line, "%8x %8x", &a, &b) == 2 && strlen(line) >= 17 && n < 4096) {
                lines[n][0] = a;
                lines[n][1] = b;
                n++;
            }
        }
        if (take) add_code(name, lines, n);
        free(lines);
    }
}

static void parse_gct(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return;
    u8 head[8];
    if (fread(head, 1, 8, f) != 8 || load_be(head, 4) != 0x00D0C0DEu) {
        fclose(f);
        return;
    }
    u32 (*lines)[2] = malloc(65536 * sizeof *lines);
    u32 n = 0;
    u8 w[8];
    while (n < 65536 && fread(w, 1, 8, f) == 8) {
        if (load_be(w, 4) == 0xF0000000u) break;
        lines[n][0] = (u32)load_be(w, 4);
        lines[n][1] = (u32)load_be(w + 4, 4);
        n++;
    }
    fclose(f);
    add_code(base_name(path), lines, n);
    free(lines);
}

/* ---- Riivolution ---- */
typedef struct { char name[32]; char attr[12][2][260]; int n, closing, self; } Tag;
static const char* attr(const Tag* t, const char* k) {
    for (int i = 0; i < t->n; i++)
        if (!_stricmp(t->attr[i][0], k)) return t->attr[i][1];
    return NULL;
}
/* The next tag from p, or NULL at the end. Comments and <?xml?> are passed over. */
static const char* next_tag(const char* p, Tag* t) {
    for (;;) {
        p = strchr(p, '<');
        if (!p) return NULL;
        if (!strncmp(p, "<!--", 4)) {
            p = strstr(p, "-->");
            if (!p) return NULL;
            continue;
        }
        if (p[1] == '?' || p[1] == '!') { p++; continue; }
        break;
    }
    memset(t, 0, sizeof *t);
    p++;
    if (*p == '/') { t->closing = 1; p++; }
    int k = 0;
    while (*p && !isspace((unsigned char)*p) && *p != '>' && *p != '/' && k < 31) t->name[k++] = *p++;
    for (;;) {
        while (isspace((unsigned char)*p)) p++;
        if (!*p) return NULL;
        if (*p == '/') { t->self = 1; p++; continue; }
        if (*p == '>') return p + 1;
        char key[260] = "";
        k = 0;
        while (*p && *p != '=' && !isspace((unsigned char)*p) && *p != '>' && k < 259) key[k++] = *p++;
        while (isspace((unsigned char)*p)) p++;
        if (*p != '=') continue;
        p++;
        while (isspace((unsigned char)*p)) p++;
        char q = *p;
        if (q != '"' && q != '\'') continue;
        p++;
        const char* e = strchr(p, q);
        if (!e) return NULL;
        if (t->n < 12) {
            snprintf(t->attr[t->n][0], 260, "%s", key);
            snprintf(t->attr[t->n][1], 260, "%.*s", (int)(e - p < 259 ? e - p : 259), p);
            t->n++;
        }
        p = e + 1;
    }
}

/* The mod's file for an external path: under the patch's root, or from the mod's top (the SD card's root). */
static void external_path(char* out, size_t cap, const char* mod, const char* root, const char* ext) {
    while (*ext == '/') ext++;
    while (root && *root == '/') root++;
    char a[1024];
    snprintf(a, sizeof a, "%s/%s%s%s", mod, root ? root : "", root && *root ? "/" : "", ext);
    slashes(a);
    DWORD at = GetFileAttributesA(a);
    if (at == INVALID_FILE_ATTRIBUTES) snprintf(a, sizeof a, "%s/%s", mod, ext);
    snprintf(out, cap, "%s", a);
}

static void parse_riivolution(const char* path, const char* mod) {
    char* x = read_text(path);
    if (!x) return;
    Tag t;
    const char* p = x;
    /* Which game? */
    int other = 0;
    while ((p = next_tag(p, &t)))
        if (!t.closing && !_stricmp(t.name, "id") && attr(&t, "game") && _strnicmp(attr(&t, "game"), game, strlen(attr(&t, "game"))))
            other = 1;
    if (other) {
        fprintf(report, "Mods: %s: %s is for another game\n", cur->name, base_name(path));
        cur->other_game++;
        free(x);
        return;
    }
    /* The options' choices: each option's default, or its first choice. */
    char on[64][64];
    int on_count = 0, choice = 0, chosen = 0;
    p = x;
    while ((p = next_tag(p, &t))) {
        if (!_stricmp(t.name, "option") && !t.closing) {
            const char* d = attr(&t, "default");
            chosen = d ? atoi(d) : 1;
            choice = 0;
        } else if (!_stricmp(t.name, "choice") && !t.closing) {
            choice++;
        } else if (!_stricmp(t.name, "patch") && !t.closing && choice && choice == chosen && attr(&t, "id") && on_count < 64) {
            snprintf(on[on_count++], 64, "%s", attr(&t, "id"));
        } else if (!_stricmp(t.name, "option") && t.closing) {
            choice = chosen = 0;
        }
    }
    /* The patches switched on. */
    p = x;
    int in_options = 0, in_patch = 0;
    char root[260] = "";
    while ((p = next_tag(p, &t))) {
        if (!_stricmp(t.name, "options")) { in_options = !t.closing; continue; }
        if (in_options) continue;
        if (!_stricmp(t.name, "patch")) {
            if (t.closing) { in_patch = 0; continue; }
            const char* id = attr(&t, "id");
            in_patch = 0;
            for (int i = 0; id && i < on_count; i++)
                if (!strcmp(on[i], id)) in_patch = 1;
            snprintf(root, sizeof root, "%s", attr(&t, "root") ? attr(&t, "root") : "");
            if (t.self) in_patch = 0;
            continue;
        }
        if (!in_patch || t.closing) continue;
        const char *disc = attr(&t, "disc"), *ext = attr(&t, "external");
        char full[1024];
        if (!_stricmp(t.name, "file") && ext) {
            if (attr(&t, "offset") && strtoul(attr(&t, "offset"), NULL, 0)) {
                fprintf(report, "Mods: %s: a patch into part of %s needs Dolphin\n", cur->name, disc ? disc : ext);
                cur->need_dolphin++;
                continue;
            }
            external_path(full, sizeof full, mod, root, ext);
            if (disc) add_disc_file(disc, full, disc[0] != '/');
            else add_disc_file(base_name(full), full, 1);
        } else if (!_stricmp(t.name, "folder") && ext) {
            external_path(full, sizeof full, mod, root, ext);
            FolderArg a = {disc ? (disc[0] == '/' ? disc + 1 : disc) : "", disc == NULL};
            const char* rec = attr(&t, "recursive");
            if (rec && !_stricmp(rec, "false")) { /* only the folder's own files */
                char pattern[1100];
                snprintf(pattern, sizeof pattern, "%s/*", full);
                WIN32_FIND_DATAA f;
                HANDLE h = FindFirstFileA(pattern, &f);
                if (h != INVALID_HANDLE_VALUE) {
                    do {
                        if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                        char one[1300];
                        snprintf(one, sizeof one, "%s/%s", full, f.cFileName);
                        folder_file(one, f.cFileName, &a);
                    } while (FindNextFileA(h, &f));
                    FindClose(h);
                }
            } else {
                walk(full, "", folder_file, &a);
            }
        } else if (!_stricmp(t.name, "memory") && attr(&t, "offset")) {
            u32 address = (u32)strtoul(attr(&t, "offset"), NULL, 16);
            MemPatch m = {address, 0, NULL, NULL};
            if (!attr(&t, "value")) {
                fprintf(report, "Mods: %s: a memory patch from a file or search needs Dolphin\n", cur->name);
                cur->need_dolphin++;
                continue;
            }
            m.size = (u32)hex_bytes(attr(&t, "value"), &m.value);
            if (attr(&t, "original")) hex_bytes(attr(&t, "original"), &m.original);
            if (in_code(address, m.size)) {
                fprintf(report, "Mods: %s: the memory patch at %08X changes the game's program: needs Dolphin\n", cur->name, address);
                cur->need_dolphin++;
                free(m.value);
                free(m.original);
                continue;
            }
            if (patch_count == patch_cap) {
                patch_cap = patch_cap ? patch_cap * 2 : 32;
                patches = realloc(patches, patch_cap * sizeof *patches);
            }
            patches[patch_count++] = m;
            cur->patches++;
        }
    }
    free(x);
}

/* ---- reading one mod ---- */
static int has_riivolution, include_off;
void mods_include_disabled(int on) { include_off = on; }
static void mod_file(const char* full, const char* rel, void* arg) {
    (void)arg;
    const char* name = base_name(rel);
    if (!_strnicmp(name, "tex1_", 5) && ends_with(name, ".png")) {
        add_texture(full, name);
    } else if (!_strnicmp(name, "tex1_", 5) && ends_with(name, ".dds")) {
        static int noted;
        if (!noted++) fprintf(report, "Mods: %s: DDS textures aren't read yet; PNG ones are\n", cur->name);
        cur->need_dolphin++;
    } else if (ends_with(name, ".xml") && !online_only) {
        char* x = read_text(full);
        if (x && strstr(x, "<wiidisc")) {
            has_riivolution = 1;
            /* Riivolution's paths start at the SD card's root: the folder that holds "riivolution". */
            char sd[1024];
            snprintf(sd, sizeof sd, "%s", full);
            slashes(sd);
            char* r = NULL;
            for (char* q = sd; (q = strchr(q, '/')); q++)
                if (!_strnicmp(q, "/riivolution/", 13)) r = q;
            if (r) *r = 0;
            else snprintf(sd, sizeof sd, "%s", cur->mod);
            parse_riivolution(full, sd);
        }
        free(x);
    } else if ((ends_with(name, ".ini") || ends_with(name, ".txt")) && !online_only) {
        char* x = read_text(full);
        if (x && ends_with(name, ".ini") && (strstr(x, "[Gecko]") || strstr(x, "[ActionReplay]"))) parse_codes(x, 1);
        else if (x && ends_with(name, ".txt") && strchr(x, '$')) parse_codes(x, 0);
        free(x);
    } else if (ends_with(name, ".gct") && !online_only) {
        parse_gct(full);
    }
}

static void read_mod(const char* folder, const char* name) {
    if (mod_count == 64) return;
    char mod[800];
    snprintf(mod, sizeof mod, "%s/%s", folder, name);
    slashes(mod);
    char off[900];
    snprintf(off, sizeof off, "%s/disabled", mod);
    u32 ignored;
    if (file_size(off, &ignored) && !include_off) return; /* switched off in Recomp Hub */
    cur = &mods[mod_count++];
    memset(cur, 0, sizeof *cur);
    cur->name = str_dup(name);
    cur->mod = str_dup(mod);
    has_riivolution = 0;
    walk(mod, "", mod_file, NULL);
    if (!has_riivolution && !online_only) { /* a plain copy of the disc's files: "files", or "DATA/files" */
        static const char* plain[] = {"files", "DATA/files", "data/files"};
        for (int i = 0; i < 3; i++) {
            char dir[1000];
            snprintf(dir, sizeof dir, "%s/%s", mod, plain[i]);
            DWORD a = GetFileAttributesA(dir);
            if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY)) continue;
            FolderArg arg = {"", 0};
            walk(dir, "", folder_file, &arg);
            break;
        }
    }
    fprintf(report, "Mods: %s: %u textures, %u disc files, %u codes, %u memory patches%s%s\n", cur->name, cur->textures,
            cur->files, cur->codes, cur->patches, cur->need_dolphin ? "; parts need Dolphin" : "",
            cur->other_game ? "; parts are for another game" : "");
}

void mods_load(const char* given, const char* game_id, int online) {
    char folder[MAX_PATH];
    if (given) {
        snprintf(folder, sizeof folder, "%s", given);
    } else { /* "mods" beside the game */
        GetModuleFileNameA(NULL, folder, sizeof folder);
        char* slash = strrchr(folder, '\\');
        if (slash) snprintf(slash + 1, sizeof folder - (size_t)(slash + 1 - folder), "mods");
    }
    snprintf(game, sizeof game, "%s", game_id);
    online_only = online;
    WIN32_FIND_DATAA f;
    char pattern[700];
    snprintf(pattern, sizeof pattern, "%s/*", folder);
    HANDLE h = FindFirstFileA(pattern, &f);
    if (h == INVALID_HANDLE_VALUE) return;
    /* In name order, so which mod wins a clash doesn't depend on the file system. */
    char names[64][MAX_PATH];
    int n = 0;
    do {
        if ((f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && f.cFileName[0] != '.' && n < 64) snprintf(names[n++], MAX_PATH, "%s", f.cFileName);
    } while (FindNextFileA(h, &f));
    FindClose(h);
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++)
            if (_stricmp(names[j], names[i]) < 0) {
                char t[MAX_PATH];
                memcpy(t, names[i], MAX_PATH);
                memcpy(names[i], names[j], MAX_PATH);
                memcpy(names[j], t, MAX_PATH);
            }
    for (int i = 0; i < n; i++) read_mod(folder, names[i]);
    loaded = n > 0;
    if (online && n) fprintf(report, "Mods: online, so only texture packs are used\n");
    fflush(report);
}

/* ---- applying ---- */
void mods_patch_memory(void) {
    for (u32 i = 0; i < patch_count; i++) {
        MemPatch* m = &patches[i];
        u8* at = plain_memory(m->address & 0x3FFFFFFFu, m->size);
        if (!at) continue;
        if (m->original && memcmp(at, m->original, m->size)) continue;
        memcpy(at, m->value, m->size);
        patches_applied++;
    }
}

static u8* mem(u32 address, u32 size) { return plain_memory(address & 0x3FFFFFFFu, size); }

static void run_code(const Code* c) {
    u32 ba = 0x80000000u, skip = 0; /* skip: how many ifs deep in a false one */
    for (u32 i = 0; i < c->count; i++) {
        u32 w0 = c->lines[i][0], w1 = c->lines[i][1], type = (w0 >> 24) & 0xEE;
        u32 address = ba + (w0 & 0x01FFFFFFu);
        if (type >= 0x20 && type <= 0x2E) {
            if ((w0 & 1) && skip) skip--; /* an if that ends the one before it */
            if (skip) { skip++; continue; }
            address &= ~1u;
            int yes;
            if (type <= 0x26) {
                u8* p = mem(address, 4);
                u32 v = p ? (u32)load_be(p, 4) : 0;
                yes = type == 0x20 ? v == w1 : type == 0x22 ? v != w1 : type == 0x24 ? v > w1 : v < w1;
            } else {
                u8* p = mem(address, 2);
                u32 v = (p ? (u32)load_be(p, 2) : 0) & ~(w1 >> 16) & 0xFFFFu, want = w1 & 0xFFFFu;
                yes = type == 0x28 ? v == want : type == 0x2A ? v != want : type == 0x2C ? v > want : v < want;
            }
            if (!yes) skip = 1;
            continue;
        }
        if (type == 0xE2) {
            u32 n = w0 & 0xFF;
            skip = skip > n ? skip - n : 0;
            if (w1 >> 16) ba = w1 & 0xFFFF0000u;
            continue;
        }
        if (type == 0xE0) {
            skip = 0;
            if (w1 >> 16) ba = w1 & 0xFFFF0000u;
            continue;
        }
        if (type == 0xF0) return;
        if (skip) {
            if (type == 0x06) i += (w1 + 7) / 8;
            continue;
        }
        switch (type) {
        case 0x00: {
            u32 count = (w1 >> 16) + 1;
            u8* p = mem(address, count);
            if (p) memset(p, (int)(w1 & 0xFF), count);
            break;
        }
        case 0x02: {
            u32 count = (w1 >> 16) + 1;
            u8* p = mem(address, count * 2);
            for (u32 k = 0; p && k < count; k++) store_be(p + k * 2, w1 & 0xFFFF, 2);
            break;
        }
        case 0x04: {
            u8* p = mem(address & ~3u, 4);
            if (p) store_be(p, w1, 4);
            break;
        }
        case 0x06: {
            u8* p = mem(address, w1);
            for (u32 k = 0; k < w1 && i + 1 + k / 8 < c->count; k++) {
                u32 word = c->lines[i + 1 + k / 8][(k % 8) / 4];
                if (p) p[k] = (u8)(word >> (24 - 8 * (k % 4)));
            }
            i += (w1 + 7) / 8;
            break;
        }
        default:
            break;
        }
    }
}

void mods_field(void) {
    for (u32 i = 0; i < code_count; i++) run_code(&codes[i]);
}

void mods_write_report(void) {
    if (!loaded && !texture_count) return;
    fprintf(report, "mods: %d on; textures %u in packs, %u drawn, %u unreadable; disc files %u (%u used); codes %u; memory "
            "patches %u of %u applied\n", mod_count, texture_count, textures_used, textures_failed, disc_file_count, files_used,
            code_count, patches_applied, patch_count);
    for (int i = 0; i < mod_count; i++)
        if (mods[i].need_dolphin) fprintf(report, "mods: %s has %u parts that need Dolphin\n", mods[i].name, mods[i].need_dolphin);
    for (u32 i = 0; i < code_count; i++) /* what each code's first write left, to see a code took */
        for (u32 k = 0; k < codes[i].count; k++)
            if (((codes[i].lines[k][0] >> 24) & 0xEE) == 0x04) {
                u32 address = 0x80000000u | (codes[i].lines[k][0] & 0x01FFFFFCu);
                u8* p = mem(address, 4);
                fprintf(report, "mods: code \"%s\": %08X holds %08X\n", codes[i].name, address, p ? (u32)load_be(p, 4) : 0);
                break;
            }
}
