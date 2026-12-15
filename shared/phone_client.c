/* FruitBasket registers one home picture for this entire app session. */
#include <client.c>
#include "media_theme.h"
#include "media_art.h"
#ifndef APP_ICON_GLYPH
#error "A dedicated home icon is required"
#endif
_Static_assert(PIC_INTRO != PIC_BADGE && PIC_INTRO < APP_MUTABLE_PICS && PIC_BADGE < APP_MUTABLE_PICS,
               "Dedicated in-app picture slots required");

static int home_initialized;

void media_apply(unsigned style, unsigned icon)
{
    if (style >= 8) style = 7;
    unsigned next = icon && icon <= 8 ? icon - 1 : style;
    phone_picture(PIC_INTRO, media_intros[style], sizeof media_intros[0]);
    phone_picture(PIC_BADGE, media_badges[next], sizeof media_badges[0]);

    /* app_init runs before registration. Keep the same bytes on reconnect.
     * Leave the SDK's Vice Pink default intact if the slot is unavailable. */
    if (home_initialized) return;
    home_initialized = 1;
    const int last = APP_NPICS - 1;
    if (g_reg || g_pdata[last] || APP_PICS[last].key || APP_PICS[last].size != sizeof media_icons[0]) return;
    g_pdata[last] = malloc(sizeof media_icons[0]);
    if (g_pdata[last]) memcpy(g_pdata[last], media_icons[next], sizeof media_icons[0]);
}
