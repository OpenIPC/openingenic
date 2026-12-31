/* SPDX-License-Identifier: MIT */
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "audio_common.h"
#include "audio_process.h"
#include "deps.h"

#define TAG "AudioProcess"

static int file_is_exist(const char *path)
{
	if (!path || !*path) {
		ERR("fun:%s,strFilePath is empty\n", __func__);
		return -1;
	}
	return access(path, F_OK) ? -1 : 0;
}

static void *open_shared_library(const char *path)
{
	void *lib = dlopen(path, RTLD_LAZY);

	if (!lib) ERR("fun:%s dlopen failed.\n", __func__);
	return lib;
}

/* The first directory of a colon list that has the file decides. */
static void *user_defined_lib_path(const char *paths, const char *file)
{
	char *path = malloc(strlen(paths) + strlen(file) + 2);
	void *lib = 0;

	if (!path) {
		ERR("fun:%s,malloc space failed\n", __func__);
		return 0;
	}
	while (*paths) {
		size_t n = strcspn(paths, ":");
		memcpy(path, paths, n);
		path[n] = '/';
		strcpy(path + n + 1, file);
		if (!file_is_exist(path)) {
			lib = open_shared_library(path);
			break;
		}
		paths += n;
		if (*paths) paths++;
	}
	free(path);
	return lib;
}

static void *default_lib_path(const char **dirs, int num, const char *file)
{
	char path[256];
	void *lib;
	int i;

	for (i = 0; i < num; i++) {
		if (snprintf(path, sizeof path, "%s/%s", dirs[i], file) >= (int)sizeof path)
			continue;
		if (file_is_exist(path)) {
			INFO("file:%s is not exist\n", path);
			continue;
		}
		if ((lib = open_shared_library(path))) return lib;
	}
	return 0;
}

void *load_audioProcess_library(const char **dirs, int num, const char *file, const char *paths)
{
	void *lib = 0;

	if (paths) lib = user_defined_lib_path(paths, file);
	return lib ? lib : default_lib_path(dirs, num, file);
}

int free_audioProcess_library(void *lib)
{
	return lib && dlclose(lib) ? -1 : 0;
}

int get_fun_address(void *lib, const struct fun_address *f, int num)
{
	int i;

	if (!lib || !f || num < 1) {
		ERR("fun:%s,handle or funArr or num is not right value\n", __func__);
		return -1;
	}
	for (i = 0; i < num; i++) {
		*(void **)f[i].ptr = dlsym(lib, f[i].name);
		if (dlerror()) {
			ERR("line:%d,funName:%s dlsym failed\n", __LINE__, f[i].name);
			return -1;
		}
	}
	return 0;
}

int load_agc(struct agc_api *a)
{
	return get_fun_address(g_lib_audioProcess_handle, (struct fun_address[]){
		{ "audio_process_agc_create", &a->create },
		{ "audio_process_agc_set_config", &a->set_config },
		{ "audio_process_agc_get_config", &a->get_config },
		{ "audio_process_agc_process", &a->process },
		{ "audio_process_agc_free", &a->free } }, 5);
}

int load_ns(struct ns_api *a)
{
	return get_fun_address(g_lib_audioProcess_handle, (struct fun_address[]){
		{ "audio_process_ns_create", &a->create },
		{ "audio_process_ns_set_config", &a->set_config },
		{ "audio_process_ns_get_config", &a->get_config },
		{ "audio_process_ns_process", &a->process },
		{ "audio_process_ns_free", &a->free } }, 5);
}

int load_aec(struct aec_api *a)
{
	return get_fun_address(g_lib_audioProcess_handle, (struct fun_address[]){
		{ "audio_process_aec_create", &a->create },
		{ "audio_process_aec_process", &a->process },
		{ "audio_process_aec_free", &a->free } }, 3);
}

int load_hpf(struct hpf_api *a)
{
	return get_fun_address(g_lib_audioProcess_handle, (struct fun_address[]){
		{ "audio_process_hpf_create", &a->create },
		{ "audio_process_hpf_process", &a->process },
		{ "audio_process_hpf_free", &a->free } }, 3);
}

int load_hs(struct hs_api *a)
{
	return get_fun_address(g_lib_audioProcess_handle, (struct fun_address[]){
		{ "audio_process_hs_create", &a->create },
		{ "audio_process_hs_process", &a->process },
		{ "audio_process_hs_free", &a->free } }, 3);
}

int effect_samples(int rate)
{
	switch (rate) {
	case 8000: return 80;
	case 16000: case 32000: case 48000: return 160;
	}
	return 0;
}

int agc_run(struct agc *a, void *buf, int len, const char *who)
{
	int16_t *p = buf;
	int n = len / (2 * a->samples), mic = 0;
	uint8_t saturated[4] = { 0 };

	for (; n > 0; n--, p += a->samples) {
		int16_t *in = p, *out = p;
		if (a->api.process(a->handle, &in, 1, a->samples, &out, 127, &mic, 0, saturated)) {
			printf("%s, line %d : agc proccess error\n", who, __LINE__);
			return -1;
		}
	}
	return 0;
}
