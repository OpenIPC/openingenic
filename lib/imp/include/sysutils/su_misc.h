/* SPDX-License-Identifier: MIT */
/*
 * GPIO keys and LEDs.
 */
#ifndef __SU_MISC_H__
#define __SU_MISC_H__

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
	KEY_RELEASED,
	KEY_PRESSED,
} SUKeyEvent;

typedef enum {
	LED_OFF,
	LED_ON,
} SULedCmd;

/*
 * Open the input device of the gpio-keys driver. Every handle gets its own
 * copy of the events. Returns the handle, or -1.
 */
int SU_Key_OpenEvent(void);
int SU_Key_CloseEvent(int evfd);

/*
 * Wait for the next key event. keyCode is a KEY_* value of linux/input.h,
 * of which only the low 8 bits are returned. Returns 0, or -1 on error.
 */
int SU_Key_ReadEvent(int evfd, int *keyCode, SUKeyEvent *event);

/*
 * Turn the interrupt of a key off and on again. A disabled key neither gives
 * events nor wakes up the system. Return 0, or -1 on error.
 */
int SU_Key_DisableEvent(int keyCode);
int SU_Key_EnableEvent(int keyCode);

/*
 * Switch the LED that the board file calls led<ledNum>. Returns 0, or -1 on
 * error. Not on T31.
 */
int SU_LED_Command(int ledNum, SULedCmd cmd);

#ifdef __cplusplus
}
#endif

#endif /* __SU_MISC_H__ */
