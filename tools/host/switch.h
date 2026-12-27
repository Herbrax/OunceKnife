// Minimal host stub of <switch.h> for compiling/ui-testing OunceKnife's UI on
// a PC (tools/host). NOT used in the Switch build.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int32_t s32;
typedef int64_t s64;
typedef u32 Result;

#define MAKERESULT(mod, desc) ((((u32)(mod)) << 9) | ((u32)(desc)))
#define R_SUCCEEDED(res) (((res) & 0x80000000u) == 0)
#define R_FAILED(res) (!R_SUCCEEDED(res))

typedef struct { u64 buttons; } PadState;

enum { HidNpadStyleSet_NpadStandard = 1 };

enum {
    HidNpadButton_A = 1ULL << 0,
    HidNpadButton_B = 1ULL << 1,
    HidNpadButton_X = 1ULL << 2,
    HidNpadButton_Y = 1ULL << 3,
    HidNpadButton_L = 1ULL << 6,
    HidNpadButton_R = 1ULL << 7,
    HidNpadButton_ZL = 1ULL << 8,
    HidNpadButton_ZR = 1ULL << 9,
    HidNpadButton_Plus = 1ULL << 10,
    HidNpadButton_Minus = 1ULL << 11,
    HidNpadButton_Up = 1ULL << 12,
    HidNpadButton_Down = 1ULL << 13,
    HidNpadButton_Left = 1ULL << 14,
    HidNpadButton_Right = 1ULL << 15,
    HidNpadButton_AnyUp = HidNpadButton_Up,
    HidNpadButton_AnyDown = HidNpadButton_Down,
    HidNpadButton_AnyLeft = HidNpadButton_Left,
    HidNpadButton_AnyRight = HidNpadButton_Right,
};

typedef struct { s32 x, y; } HidTouchPoint;
typedef struct { s32 count; HidTouchPoint touches[16]; } HidTouchScreenState;

typedef struct { int dummy; } NWindow;
typedef struct { int width, height; } Framebuffer;

enum { PIXEL_FORMAT_RGBA_8888 = 0 };
typedef enum {
    AppletOperationMode_Handheld = 0,
    AppletOperationMode_Console = 1,
} AppletOperationMode;

void padConfigureInput(u32 id, u64 style);
void padInitializeDefault(PadState *p);
void padUpdate(PadState *p);
u64 padGetButtons(const PadState *p);
Result hidInitializeTouchScreen(void);
int hidGetTouchScreenStates(HidTouchScreenState *state, size_t count);
NWindow *nwindowGetDefault(void);
Result framebufferCreate(Framebuffer *fb, NWindow *win, u32 w, u32 h, u32 fmt, u32 nb);
Result framebufferMakeLinear(Framebuffer *fb);
void framebufferClose(Framebuffer *fb);
void *framebufferBegin(Framebuffer *fb, u32 *stride);
void framebufferEnd(Framebuffer *fb);
AppletOperationMode appletGetOperationMode(void);
bool appletMainLoop(void);
u64 armGetSystemTick(void);
u64 armTicksToNs(u64 tick);
void svcSleepThread(u64 ns);

#ifdef __cplusplus
}
#endif
