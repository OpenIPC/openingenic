/* SPDX-License-Identifier: MIT */
/* The ini file with the settings of the effects (T23, T41). */
#ifndef PROFILE_H
#define PROFILE_H

/* Path of the file, also handed to the echo canceller. */
extern char pathbuff[128];

/* The value goes to value, however long it is. Returns its length or -1. */
int read_profile(const char *file, const char *section, const char *key, char *value);
int write_profile(const char *file, const char *section, const char *key, const char *value);

/* The same with room for a value of size - 1 characters, and from pathbuff. */
int profile_get(const char *section, const char *key, char *value, int size);
/* 1 if the value is "true", 0 if it is something else, -1 without one. */
int profile_on(const char *section, const char *key);

#endif
