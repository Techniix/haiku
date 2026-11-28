/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef THREAD_TLS_LIB_H
#define THREAD_TLS_LIB_H

/*!	A test library for thread_tls_test: one initialised __thread variable
	(.tdata) and one zero-initialised __thread array (.tbss) of the given
	size, and functions returning their addresses in the calling thread.
	The test looks the functions up with dlsym() for the libraries it loads
	with dlopen(), and calls them directly for the DT_NEEDED one.
*/

#define THREAD_TLS_LIB(name, initialValue, bssSize) \
	__thread unsigned name##_value = (initialValue); \
	__thread unsigned char name##_zeroes[bssSize]; \
	\
	unsigned* name##_value_address(void); \
	unsigned char* name##_zeroes_address(void); \
	unsigned name##_zeroes_size(void); \
	\
	__attribute__((visibility("default"))) unsigned* \
	name##_value_address(void) \
	{ \
		return &name##_value; \
	} \
	\
	__attribute__((visibility("default"))) unsigned char* \
	name##_zeroes_address(void) \
	{ \
		return name##_zeroes; \
	} \
	\
	__attribute__((visibility("default"))) unsigned \
	name##_zeroes_size(void) \
	{ \
		return (bssSize); \
	}

#endif	// THREAD_TLS_LIB_H
