/* doom_window.c - see doom_window.h. The board's only: ESP32-S3, IDF 4.4. */
#if defined(RB_DOOM) && RB_DOOM && defined(ESP_PLATFORM)

#include "doom_window.h"

#include <stdint.h>
#include <string.h>
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp32s3/rom/cache.h"
#include "soc/mmu.h"

/* IDF's own, not in its public headers: the flash driver's lock, and the way it stops everything that
 * could use the caches while it changes the map (the other core too). */
void spi_flash_op_lock(void);
void spi_flash_op_unlock(void);
void spi_flash_disable_interrupts_caches_and_other_cpu(void);
void spi_flash_enable_interrupts_caches_and_other_cpu(void);

extern uint8_t _doom_data_start[], _doom_data_end[], _doom_bss_start[], _doom_bss_end[];

/* The variables' starting values: tools/doom_build.py fills this in the linked file and fails the build
 * if they do not fit. The first words say it did. */
#define DATA_MAX (124 * 1024)
#define FILLED   0x444f4f4du
DOOM_WINDOW_IMAGE(doom_data_image, DATA_MAX);
const doom_window_t k_doom_window = { _doom_data_start, _doom_data_end, _doom_bss_start, _doom_bss_end, &doom_data_image.filled };

#define PAGE   MMU_PAGE_SIZE
#define ENTRY(va) (((uint32_t)(va) & BUS_ADDR_MASK) / PAGE)
#define PAGES_MAX 32

static void *s_mem;
static const doom_window_t *s_open;

size_t doom_window_size(const doom_window_t *w)
{
    const size_t n = (size_t)(w->bss_end - w->data);
    return (n + PAGE - 1) / PAGE * PAGE;
}

/* The map's entries for n pages from va, all at once, with nothing running that could use them. */
static void IRAM_ATTR __attribute__((noinline)) map_set(uint32_t va, const uint32_t *e, int n)
{
    volatile uint32_t *t = FLASH_MMU_TABLE + ENTRY(va);
    spi_flash_disable_interrupts_caches_and_other_cpu();
    for (int i = 0; i < n; ++i) t[i] = e[i];
    Cache_Invalidate_Addr(va, (uint32_t)n * PAGE);
    spi_flash_enable_interrupts_caches_and_other_cpu();
}

bool doom_window_open(const doom_window_t *w)
{
    const uint32_t va = (uint32_t)w->data, len = (uint32_t)(w->data_end - w->data);
    const size_t size = doom_window_size(w);
    const int n = (int)(size / PAGE);
    const volatile uint32_t *t = FLASH_MMU_TABLE;
    uint32_t e[PAGES_MAX];
    const volatile uint32_t *img = w->image;                    /* (what the build wrote, not what is above) */

    if (s_mem || n > PAGES_MAX || img[0] != FILLED || img[1] != len) return false;
    for (int i = 0; i < n; ++i)
        if (!(t[ENTRY(va) + i] & MMU_INVALID)) return false;    /* somebody's after all */

    uint8_t *p = heap_caps_aligned_alloc(PAGE, size, MALLOC_CAP_SPIRAM);
    if (!p) return false;
    for (int i = 0; i < n; ++i) e[i] = t[ENTRY(p) + i];         /* the same PSRAM pages, seen from va too */

    /* From here to the close the pages are the window's alone: what the cache holds of them under the
     * heap's address goes out first, or it would be written over the game later. */
    spi_flash_op_lock();
    Cache_WriteBack_Addr((uint32_t)p, size);
    Cache_Invalidate_Addr((uint32_t)p, size);
    map_set(va, e, n);
    spi_flash_op_unlock();

    memcpy(w->data, w->image + 4, len);
    memset(w->bss, 0, (size_t)(w->bss_end - w->bss));
    s_mem = p;
    s_open = w;
    return true;
}

void doom_window_close(void)
{
    uint32_t e[PAGES_MAX];
    if (!s_mem) return;
    const size_t size = doom_window_size(s_open);
    uint8_t *const va = s_open->data;
    for (int i = 0; i < PAGES_MAX; ++i) e[i] = MMU_INVALID;
    spi_flash_op_lock();
    Cache_Invalidate_Addr((uint32_t)va, size);    /* unwritten, and never to be */
    map_set((uint32_t)va, e, (int)(size / PAGE));
    Cache_Invalidate_Addr((uint32_t)s_mem, size);
    spi_flash_op_unlock();
    heap_caps_free(s_mem);
    s_mem = NULL;
}

#endif
