/* SPDX-License-Identifier: MIT */
/* The settings file, usually /etc/webrtc_profile.ini. */
#ifndef PROFILE_H
#define PROFILE_H

enum { PROFILE_VALUE = 101 };

/* The value of key in a section, or -1 with a message. Returns its length. */
int read_profile(const char *file, const char *section, const char *key, char value[PROFILE_VALUE]);

#endif
