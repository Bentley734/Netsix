/* Build once with each app's output directory on the include path. */
#include "../phone_client.c"
#include <stdio.h>

static void session(unsigned style, unsigned choice)
{
    const int last = APP_NPICS - 1;
    const uint8_t *expected = media_icons[choice ? choice - 1 : style];
    g_reg = home_initialized = 0;
    media_apply(style, choice);
    const uint8_t *tile = g_pdata[last];
    assert(!g_reg && tile && !memcmp(tile, expected, sizeof media_icons[0]));
    g_reg = 1;
    for (unsigned pin = 0; pin <= 8; ++pin) {
        for (unsigned theme = 0; theme < 8; ++theme) {
            media_apply(theme, pin);
            assert(intro == media_intros[theme] && badge == media_badges[pin ? pin - 1 : theme]);
            assert(g_reg && g_pdata[last] == tile && !memcmp(tile, expected, sizeof media_icons[0]));
        }
    }
    g_reg = 0; /* Reconnect and invalid values must leave the launcher unchanged. */
    media_apply(99, 99);
    assert(intro == media_intros[7] && badge == media_badges[7]);
    assert(!g_reg && g_pdata[last] == tile && !memcmp(tile, expected, sizeof media_icons[0]));
    free(g_pdata[last]);
    g_pdata[last] = NULL;
}

int main(void)
{
    const int last = APP_NPICS - 1;
    assert(APP_PICS[last].size == 65536 && !APP_PICS[last].key && APP_PICS[last].data);
    assert(APP_PICS[PIC_BADGE].size == 16384 && APP_PICS[PIC_BADGE].data);
    for (int i = 0; i < last; ++i) {
        assert(APP_PICS[i].key);
        for (int j = 0; j < i; ++j) assert(APP_PICS[i].key != APP_PICS[j].key);
    }
    assert(PIC_ICONS != PIC_BADGE && PIC_ICONS != PIC_INTRO && PIC_ICONS < last);
#ifdef PIC_DISPLAY
    assert(PIC_DISPLAY != PIC_INTRO && PIC_DISPLAY != PIC_BADGE);
#endif
    struct app_pic original[APP_NPICS];
    memcpy(original, APP_PICS, sizeof original);
    for (unsigned style = 0; style < 8; ++style)
        for (unsigned choice = 0; choice <= 8; ++choice) session(style, choice);
    g_reg = 1;
    home_initialized = 0;
    media_apply(0, 1);
    assert(g_reg && !g_pdata[last]);
    assert(!memcmp(original, APP_PICS, sizeof original));
    printf("%s: 72 startup combinations, one stable home tile, independent badges and splashes.\n", APP_NAME);
    return 0;
}
