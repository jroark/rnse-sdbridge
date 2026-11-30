/* See camera.h. */
#ifdef AA_CAMERA
#include "camera.h"
#include "log.h"

#define CLOCKS 0xffcc0024            /* bit 16: the video input's clock stopped */
#define VIN 0xffc51000
#define VIN_MC (VIN + 0x00)
#define VIN_MS (VIN + 0x04)          /* bits 4, 3: the buffer being filled */
#define VIN_FC (VIN + 0x08)
#define VIN_IE (VIN + 0x40)
#define VIN_OTHER 0xffc53000         /* a block beside it: what +0x00 and +0x10 are is not known */
#define IIC 0xff908000               /* an I2C master of the R-Car kind */
#define IIC_MCR (IIC + 0x04)
#define IIC_MSR (IIC + 0x0c)
#define IIC_SIER (IIC + 0x10)
#define IIC_MIER (IIC + 0x14)
#define IIC_MAR (IIC + 0x20)
#define IIC_DATA (IIC + 0x24)
#define MSR_MAT 0x01                 /* the address has gone out */
#define MSR_MDE 0x08                 /* the data register is empty */
#define MSR_MST 0x10                 /* the stop has gone out */
#define MSR_BAD 0x60                 /* no acknowledgement, or the bus lost */
#define CONVERTER 0x4c               /* the RGB converter's address (0x98 on the bus) */
#define DU 0xfff80000
#define PLANE1 (DU + 0x100)
#define DPPR (DU + 0x18)
#define FRAME (832u * 496u * 2u)     /* 0xc9800: a buffer, as the stock software has them */

static u8 *buffers;                  /* three of FRAME, from the heap */
static int on;
static u32 on_at, looked_at, moved_at;
static u32 was_ms, was_dppr, was_du14;
int camera_failed;

static void wait_ms(u32 ms)
{
    u32 t = millis();
    while (millis() - t < ms)
        panel_service();
}

/* Until one of `bits` is up in the master's status: 0; -2 the device
 * did not acknowledge (or the bus was lost); -1 nothing within 20 ms. */
static int iic_wait(u32 bits)
{
    u32 t = micros();
    for (;;) {
        u32 s = REG32(IIC_MSR);
        if (s & MSR_BAD)
            return -2;
        if (s & bits)
            return 0;
        if (micros() - t > 20000)
            return -1;
    }
}

/* n bytes to the device at addr (seven bits), polled: start and address,
 * each byte when the one before has gone, stop.  0, or the step it
 * failed at (10 the address, 20 + i byte i, 30 the stop) plus what
 * iic_wait said (so 9 is the address unanswered for 20 ms, 8 not
 * acknowledged). */
static int iic_write(u8 addr, const u8 *d, int n)
{
    int i, r;
    REG32(IIC_SIER) = 0;
    REG32(IIC_MIER) = 0;             /* polled: no interrupts */
    REG32(IIC_MCR) = 0x80;
    REG32(IIC_MSR) = 0;
    REG32(IIC_MAR) = (u32)addr << 1;
    REG32(IIC_DATA) = d[0];
    REG32(IIC_MCR) = 0x89;           /* enabled, start */
    r = iic_wait(MSR_MAT);
    if (r)
        goto bad10;
    REG32(IIC_DATA) = d[0];
    REG32(IIC_MCR) = 0x88;
    REG32(IIC_MSR) = ~(u32)(MSR_MAT | MSR_MDE) & 0x7f;
    for (i = 1; i < n; i++) {
        r = iic_wait(MSR_MDE);
        if (r) {
            r += 20 + i;
            goto stop;
        }
        REG32(IIC_DATA) = d[i];
        REG32(IIC_MSR) = ~(u32)MSR_MDE & 0x7f;
    }
    r = iic_wait(MSR_MDE);
    if (r) {
        r += 20 + n;
        goto stop;
    }
    REG32(IIC_MCR) = 0x8a;           /* stop */
    REG32(IIC_MSR) = ~(u32)MSR_MDE & 0x7f;
    r = iic_wait(MSR_MST);
    REG32(IIC_MSR) = 0;
    REG32(IIC_MCR) = 0x80;
    return r ? 30 + r : 0;
bad10:
    r += 10;
stop:
    REG32(IIC_MCR) = 0x8a;
    REG32(IIC_MSR) = 0;
    wait_ms(1);
    REG32(IIC_MCR) = 0x80;
    return r;
}

/* The display unit's registers are taken at the next picture while bit
 * 16 of its first is set, as the stock software does around a change. */
static void du_hold(int hold)
{
    if (hold)
        REG32(DU) |= 0x00010000;
    else
        REG32(DU) &= ~0x00010000u;
}

static void off(void)
{
    REG32(VIN_FC) = 0;
    REG32(VIN_IE) = 0;
    REG32(VIN_MC) = REG32(VIN_MC) & ~1u;
    REG32(VIN_OTHER + 0x10) = 0x11;
    REG32(VIN_MC) = 0x00010440;
    du_hold(1);
    REG32(DPPR) = was_dppr;
    REG32(DU + 0x14) = was_du14;
    REG32(PLANE1) = 0;
    du_hold(0);
    on = 0;
}

int camera_showing(void)
{
    return on;
}

void camera(int wanted)
{
    static const u8 settings[4][2] = { { 0x01, 0x3f }, { 0x02, 0x50 }, { 0x03, 0x10 }, { 0x11, 0x20 } };
    u32 now = millis(), i, at[3];
    int r[4];
    if (screen_width == 400)
        return;
    if (!wanted) {
        if (on) {
            alog("camera: off (the input's status %x, its interrupts %x)", REG32(VIN_MS), REG32(VIN + 0x44));
            off();
        }
        camera_failed = 0;
        return;
    }
    if (on) {
        /* Whether pictures come: the buffer being filled changes.  With
         * none for a second and a half the viewer's picture comes back,
         * until the next time. */
        u32 ms = REG32(VIN_MS);
        if (ms != was_ms) {
            was_ms = ms;
            moved_at = now;
        }
        if (now - looked_at >= 1000) {
            looked_at = now;
            alog("camera: the input's status %x, its interrupts %x", ms, REG32(VIN + 0x44));
        }
        if (now - moved_at > 1500 && now - on_at > 1500) {
            alog("camera: NO PICTURES from the input for 1.5 s: back to the viewer's");
            off();
            camera_failed = 1;
        }
        return;
    }
    if (camera_failed)
        return;
    if (!buffers) {
        u8 *p = malloc(3 * FRAME + 4096);
        if (!p) {
            alog("camera: no memory for its pictures");
            camera_failed = 1;
            return;
        }
        buffers = (u8 *)(((u32)p + 4095) & ~4095u);
    }
    memset(buffers, 0, 3 * FRAME);
    for (i = 0; i < 3; i++)
        at[i] = ((u32)buffers + i * FRAME) & 0x1fffffff;

    /* As the stock software does it when its rear view camera comes on
     * (docs/android-auto.md, "The camera"): the input's clock, the input
     * and the converter enabled, the converter's four settings, the
     * input's window and its three buffers, capture without end. */
    REG32(CLOCKS) &= ~0x00010000u;
    wait_ms(4);
    REG32(VIN_MC) = 0x00010449;
    REG32(VIN_OTHER + 0x10) = 0x11;
    wait_ms(40);
    for (i = 0; i < 4; i++)
        r[i] = iic_write(CONVERTER, settings[i], 2);
    REG32(VIN + 0x30) = at[0];
    REG32(VIN + 0x34) = at[1];
    REG32(VIN + 0x38) = at[2];
    REG32(VIN + 0x0c) = 0x013;
    REG32(VIN + 0x10) = 0x10b;
    REG32(VIN + 0x14) = 0x04e;
    REG32(VIN + 0x18) = 0x395;
    REG32(VIN + 0x1c) = 0;
    REG32(VIN + 0x20) = 0x1ef;
    REG32(VIN + 0x24) = 0;
    REG32(VIN + 0x28) = 0x340;
    REG32(VIN + 0x2c) = 0x340;
    /* The rest of the stock software's writes: the status cleared, the
     * scaling (0x50 0x800: each field's lines twice, the picture's
     * height, it seems; without these the car showed the picture
     * "cropped oddly", 2026-11-26) and its coefficients.  Its interrupts (0x40 9) are
     * left off: nothing here would answer them. */
    REG32(VIN + 0x44) = 0x8000001f;
    REG32(VIN + 0x48) = 0xf8;
    REG32(VIN + 0x50) = 0x800;
    REG32(VIN + 0x54) = 0;
    for (i = 0x80; i < 0x100; i += 0x10) {
        REG32(VIN + i) = 0;
        REG32(VIN + i + 4) = 0;
        REG32(VIN + i + 8) = 0;
    }
    REG32(VIN_FC) = 2;
    REG32(VIN_OTHER) = 0;
    REG32(VIN_OTHER + 0x10) = 0x0011;
    REG32(VIN_OTHER + 0x10) = 0x2011;
    REG32(VIN_OTHER + 0x10) = 0x3011;

    /* The display's first plane on those buffers, and no other shown. */
    was_dppr = REG32(DPPR);
    was_du14 = REG32(DU + 0x14);
    du_hold(1);
    REG32(PLANE1 + 0x00) = 0x04004031;
    REG32(PLANE1 + 0x04) = 0x340;
    REG32(PLANE1 + 0x08) = 0;
    REG32(PLANE1 + 0x10) = 0x340;
    REG32(PLANE1 + 0x14) = 0x1f0;
    REG32(PLANE1 + 0x18) = 0;
    REG32(PLANE1 + 0x1c) = 0;
    REG32(PLANE1 + 0x20) = at[0];
    REG32(PLANE1 + 0x24) = at[1];
    REG32(PLANE1 + 0x28) = at[2];
    REG32(PLANE1 + 0x30) = 0;
    REG32(PLANE1 + 0x34) = 0;
    REG32(PLANE1 + 0x38) = 0x3ff0;
    REG32(PLANE1 + 0x3c) = 0x0fff;
    REG32(PLANE1 + 0x40) = 0;
    REG32(PLANE1 + 0x44) = 0;
    REG32(PLANE1 + 0x48) = 0x7c1f;
    REG32(PLANE1 + 0x50) = 0x1f0;
    REG32(DU + 0x14) = 0x003f0000;
    REG32(DPPR) = 0x76543218;
    du_hold(0);
    on = 1;
    on_at = looked_at = moved_at = now;
    was_ms = REG32(VIN_MS);
    alog("camera: on; the converter's settings went %d %d %d %d (0 taken); the input's status %x", r[0], r[1], r[2], r[3], was_ms);
}
#endif
