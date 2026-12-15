/* Stand-in for the SDK using the actual generated picture table. */
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include "app_gen.h"
#include "pictures.h"

#define APP_MUTABLE_PICS (APP_NPICS - 1)
static uint8_t *g_pdata[APP_NPICS];
static int g_reg;
static const uint8_t *intro, *badge;
static int phone_picture(int index, const void *data, unsigned size)
{
    assert((index == PIC_INTRO || index == PIC_BADGE) && index < APP_MUTABLE_PICS);
    assert(data && size == APP_PICS[index].size);
    if (index == PIC_INTRO) intro = data;
    else badge = data;
    return 0;
}
