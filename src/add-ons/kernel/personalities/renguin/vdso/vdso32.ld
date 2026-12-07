/*
 * Version script of Renguin's i386 vDSO (vdso32.c): the names and versions
 * glibc and musl look up, as Linux's arch/x86/entry/vdso/vdso32/vdso32.lds.S
 * has them (facts of the ABI).
 */
LINUX_2.6 {
	global:
		__vdso_clock_gettime;
		__vdso_gettimeofday;
		__vdso_time;
		__vdso_clock_getres;
		__vdso_clock_gettime64;
		__vdso_clock_getres_time64;
		__vdso_getcpu;
};

LINUX_2.5 {
	global:
		__kernel_vsyscall;
		__kernel_sigreturn;
		__kernel_rt_sigreturn;
	local: *;
};
