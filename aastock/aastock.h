/* aastock: what its files share. */
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
#define REG8(a) (*(volatile u8 *)(a))
#define REG16(a) (*(volatile u16 *)(a))
#define REG32(a) (*(volatile u32 *)(a))
#define PHYS(a) ((u32)(a) & 0x1fffffff)

void say(const char *format, u32 a, u32 b);

/* main.c, for shim.c */
u32 aa_millis(void);
void aa_sleep(u32 ms);
int aa_key(int key);
int aa_key_pressed(int key);
int aa_knob_take(void);
int aa_sd_read(int slot, u32 sector, void *buf, u32 count);
void aa_sound_task(void);
void aa_sound_tick(void);
void aa_wheel_tick(void);
void aa_sound(int on);         /* shim.c: the amplifier to the phone's sound, or back */
int aa_bridge_lost(u32 ms);   /* shim.c: the bridge gave sectors and has given none for so long; said once */

#define BESIDE_STRIDE 832
u16 *beside_surface(void);
void beside_picture(void);
void beside_tick(void);
int beside_front(void);
void beside_show(int on);
void beside_task(void);
u32 beside_resets(void);
u32 *aa_table(void);          /* main.c: the stock software's table of interrupt handlers, or 0 */
void beside_yuv(u32 at, u32 mode, u32 word_4c);

/* box.c (a build with BOX): nothing without it. */
#ifdef AA_BOX
void box_tick(u32 *sp);
void box_event(u8 code, u32 value);
void box_hook(u32 *table);
void box_text(const char *line);
#else
#define box_text(line) ((void)0)
#define box_tick(sp) ((void)(sp))
#define box_event(code, value) ((void)0)
#define box_hook(table) ((void)0)
#endif
