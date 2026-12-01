/* Mods, as people make them for Dolphin: texture packs, Riivolution disc mods, and Gecko / Action Replay codes.
   See mods.c. */
#ifndef MODS_H
#define MODS_H
#include "host.h"

/* Reads every switched-on mod in folder (each mod is a folder in it; one holding a file named "disabled" is off).
   game_id: "RSPE01". online: only texture packs, which change nothing but the picture, so every PC stays the same. */
void mods_load(const char* folder, const char* game_id, int online);
void mods_include_disabled(int on); /* --check-mods 2: read switched-off mods too, to describe them */
void mods_note_code(u32 address, u32 size); /* a DOL text section: writes there change translated code, so can't apply */

/* Disc files. path is as the FST names it, "files/..."; returns the replacement's full path and size, or NULL. */
const char* mods_disc_file(const char* path, u32* size);

/* After the game is in memory: the mods' one-off memory patches (Riivolution <memory>). */
void mods_patch_memory(void);
/* Once a video field, on the CPU thread: the cheat codes. */
void mods_field(void);

/* Texture packs: Dolphin's names (tex1_<w>x<h>[_m]_<hash>[_<tlut hash>]_<format>). On the graphics thread. */
int mods_have_textures(void);
/* tex: the texture's bytes (size bytes); tlut: its palette (NULL if none) with palette_bytes room. Returns pixels in
   the GX RGBA8 layout, or NULL; *w and *h are the replacement's size, *id stays the same for the same replacement. */
const void* mods_texture(const u8* tex, u32 size, const u8* tlut, u32 palette_bytes, u32 width, u32 height, u32 format,
                         int mipmaps, u32* w, u32* h, u32* id);
/* --dump-textures <folder>: each texture the game uses, once, as a PNG named as Dolphin names it. */
void mods_dump_textures(const char* folder);
void mods_dump(const u8* tex, u32 size, const u8* tlut, u32 palette_bytes, u32 width, u32 height, u32 format, int mipmaps,
               const u8* rgba);
int mods_dumping(void);

u64 mods_xxh64(const void* data, size_t size, u64 seed);
void mods_write_report(void);

#endif
