/* Custom songs from a CustomCharts/ folder (runtime_custom_charts.c, after limen123's loader). */
#ifndef RUNTIME_CUSTOM_CHARTS_H
#define RUNTIME_CUSTOM_CHARTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Stub pages the hooks take after this tree's own (src/probe.c): about 125 stubs of up to 224 bytes. */
enum { CUSTOM_CHARTS_PAGES = 8 };

/* Scans <user>/CustomCharts (then ./CustomCharts and <game>/CustomCharts) before the game starts. */
void runtime_custom_charts_configure(const char *game_dir, const char *user_dir);
/* The hooks, in the stub area `stubs` (size bytes) after this tree's own hooks: 0, or -1 when off. */
int runtime_custom_charts_install(unsigned char *image, uint64_t module_base, unsigned char *stubs, size_t size);

/* Song IDs. Game.MusicID numbers are 16xxxxxxx; custom songs take 169000000-169999999 (a hash of
 * their song.json id) or, for "verified" ones whose song.json names a number 90000-99999,
 * 160090000-160099999. Plain arithmetic, so tests and the TFFScores code can use it alone. */
static inline uint32_t runtime_custom_charts_normalize_id(uint32_t music_id) {
    return music_id >= 90000u && music_id < 100000u ? 160000000u + music_id : music_id;
}
static inline bool runtime_custom_charts_is_verified_id(uint32_t music_id) {
    const uint32_t id = runtime_custom_charts_normalize_id(music_id);
    return id >= 160090000u && id < 160100000u;
}
static inline bool runtime_custom_charts_is_custom_id(uint32_t music_id) {
    const uint32_t id = runtime_custom_charts_normalize_id(music_id);
    return (id >= 160090000u && id < 160100000u) || (id >= 169000000u && id < 170000000u);
}

#ifdef __cplusplus
}
#endif

#endif /* RUNTIME_CUSTOM_CHARTS_H */
