/* SPDX-License-Identifier: MIT */
/*
 * The vendor's library has a server that lets other processes read its state.  We leave it out;
 * parts written to register with it find these, and so do programs that
 * link against these symbols.  Nobody but the server calls what is registered, so only the numbers
 * are checked.  Not for a run mixed with the original.
 */
#define WEAK __attribute__((weak))

static int known(unsigned mod, unsigned id) { return mod < 6 && id < 30 ? 0 : -1; }

WEAK int func_init(void) { return 0; }
WEAK int func_deinit(void) { return 0; }
WEAK int dsys_func_share_mem_register(unsigned mod, unsigned id, const char *name, void *fn) { return known(mod, id); }
WEAK int dsys_func_user_mem_register(unsigned mod, unsigned id, const char *name, void *get, void *put) { return known(mod, id); }
WEAK int dsys_func_unregister(unsigned mod, unsigned id) { return known(mod, id); }
