/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * i386 System V IPC (batch 18, roadmap R13b PR 3), without libc: the ipc
 * multiplexer (117) as glibc's i386 port calls it, and the direct calls
 * (393-402). One line per check, then "ok".
 *
 *  shm        shmget, shmat (the address returned through the third
 *             argument), shmdt, and shmctl IPC_STAT with the i386
 *             struct shmid64_ds (IPC_64); the direct calls
 *  sem        semget, semop, semctl SETVAL and GETVAL (the union's int),
 *             IPC_STAT with the i386 semid64_ds; semtimedop_time64
 *  msg        msgsnd and msgrcv with the i386 struct msgbuf (a 4-byte
 *             mtype), msgrcv through ipc's "kludge" (version 0) and
 *             directly, msgctl IPC_STAT with the i386 msqid64_ds; a
 *             message above 65528 bytes is EINVAL (review of #131)
 */

#include "sys32.h"

#define IPC_PRIVATE	0
#define IPC_CREAT	01000
#define IPC_RMID	0
#define IPC_STAT	2
#define IPC_64		0x100
#define GETVAL		12
#define SETVAL		16

#define SEMOP		1
#define SEMGET		2
#define SEMCTL		3
#define SEMTIMEDOP	4
#define MSGSND		11
#define MSGRCV		12
#define MSGGET		13
#define MSGCTL		14
#define SHMAT		21
#define SHMDT		22
#define SHMGET		23
#define SHMCTL		24

#define NR_semtimedop64	420

/* the i386 kernel's struct ipc64_perm (36 bytes) */
struct ipc64_perm32 {
	int		key;
	u32		uid, gid, cuid, cgid;
	u16		mode, pad1;
	u16		seq, pad2;
	u32		unused1, unused2;
};

struct shmid64_ds32 {
	struct ipc64_perm32	perm;
	u32		segsz;
	u32		atime, atime_high, dtime, dtime_high, ctime, ctime_high;
	int		cpid, lpid;
	u32		nattch;
	u32		unused4, unused5;
};

struct semid64_ds32 {
	struct ipc64_perm32	perm;
	u32		otime, otime_high, ctime, ctime_high;
	u32		nsems;
	u32		unused3, unused4;
};

struct msqid64_ds32 {
	struct ipc64_perm32	perm;
	u32		stime, stime_high, rtime, rtime_high, ctime, ctime_high;
	u32		cbytes, qnum, qbytes;
	int		lspid, lrpid;
	u32		unused4, unused5;
};

struct sembuf32 {
	u16		num;
	short	op;
	short	flg;
};

static long
ipc(int op, long first, long second, long third, void* ptr, long fifth)
{
	return call6(NR_ipc, op, first, second, third, ptr, fifth);
}

static int
shm_check(void)
{
	if (sizeof(struct shmid64_ds32) != 84)
		return 1;
	long id = ipc(SHMGET, IPC_PRIVATE, 8192, IPC_CREAT | 0600, 0, 0);
	if (id < 0)
		return 2;
	u32 address = 0;
	if (ipc(SHMAT, id, 0, (long)&address, 0, 0) != 0 || address == 0)
		return 3;
	((volatile char*)address)[100] = 42;
	struct shmid64_ds32 ds;
	memset(&ds, 0xaa, sizeof(ds));
	if (ipc(SHMCTL, id, IPC_STAT | IPC_64, 0, &ds, 0) != 0)
		return 4;
	if (ds.segsz != 8192 || ds.nattch != 1 || (ds.perm.mode & 0777) != 0600
		|| ds.cpid <= 0 || ds.unused5 == 0xaaaaaaaa)
		return 5;
	/* the direct calls on the same segment */
	unsigned long second = call3(NR_shmat, id, 0, 0);
	if (second == 0 || second > 0xfffff000UL || ((volatile char*)second)[100] != 42)
		return 6;
	memset(&ds, 0xaa, sizeof(ds));
	if (call3(NR_shmctl, id, IPC_STAT, &ds) != 0 || ds.nattch != 2)
		return 7;
	if (call1(NR_shmdt, second) != 0
		|| ipc(SHMDT, 0, 0, 0, (void*)address, 0) != 0)
		return 8;
	if (ipc(SHMCTL, id, IPC_RMID, 0, 0, 0) != 0)
		return 9;
	return 0;
}

static int
sem_check(void)
{
	if (sizeof(struct semid64_ds32) != 64)
		return 1;
	long id = ipc(SEMGET, IPC_PRIVATE, 2, IPC_CREAT | 0600, 0, 0);
	if (id < 0)
		return 2;
	/* through ipc, ptr points at the union semun (an int here) */
	int five = 5, none = 0;
	if (ipc(SEMCTL, id, 1, SETVAL, &five, 0) != 0)
		return 3;
	if (ipc(SEMCTL, id, 1, GETVAL, &none, 0) != 5)
		return 4;
	struct sembuf32 operation = { 1, -2, 0 };
	if (ipc(SEMOP, id, 1, 0, &operation, 0) != 0
		|| call4(NR_semctl, id, 1, GETVAL, 0) != 3)
		return 5;
	struct semid64_ds32 ds;
	memset(&ds, 0xaa, sizeof(ds));
	if (call4(NR_semctl, id, 0, IPC_STAT, &ds) != 0
		|| ds.nsems != 2 || (ds.perm.mode & 0777) != 0600)
		return 6;
	memset(&ds, 0xaa, sizeof(ds));
	u32 dsPointer = (u32)&ds;
	if (ipc(SEMCTL, id, 0, IPC_STAT | IPC_64, &dsPointer, 0) != 0
		|| ds.nsems != 2)
		return 7;
	/* would block: a 10 ms timeout (64-bit timespec) gives EAGAIN */
	struct sembuf32 wait = { 0, -1, 0 };
	struct timespec64 timeout = { 0, 10000000 };
	if (call4(NR_semtimedop64, id, &wait, 1, &timeout) != -11)
		return 8;
	if (call3(NR_semctl, id, 0, IPC_RMID) != 0)
		return 9;
	return 0;
}

struct message32 {
	int		type;
	char	text[16];
};

static int
msg_check(void)
{
	if (sizeof(struct msqid64_ds32) != 88)
		return 1;
	long id = ipc(MSGGET, IPC_PRIVATE, IPC_CREAT | 0600, 0, 0, 0);
	if (id < 0)
		return 2;
	struct message32 out = { 7, "seven" };
	if (ipc(MSGSND, id, 6, 0, &out, 0) != 0)
		return 3;
	struct message32 two = { 9, "nine" };
	if (call4(NR_msgsnd, id, &two, 5, 0) != 0)
		return 4;
	struct msqid64_ds32 ds;
	memset(&ds, 0xaa, sizeof(ds));
	/* (Haiku keeps no byte count: cbytes is not checked) */
	if (ipc(MSGCTL, id, IPC_STAT | IPC_64, 0, &ds, 0) != 0 || ds.qnum != 2
		|| ds.unused5 != 0)
		return 5;
	/* version 0: ptr is { msgp, msgtyp } */
	struct message32 in;
	memset(&in, 0, sizeof(in));
	u32 kludge[2] = { (u32)&in, 9 };
	if (ipc(MSGRCV, id, sizeof(in.text), 0, kludge, 0) != 5 || in.type != 9
		|| !same(in.text, "nine"))
		return 6;
	memset(&in, 0, sizeof(in));
	if (call5(NR_msgrcv, id, &in, sizeof(in.text), 0, 0) != 6
		|| in.type != 7 || !same(in.text, "seven"))
		return 7;
	/* review of #131 (b): above Renguin's 65528-byte limit, EINVAL (it
	   was EFAULT from 65529 on; security model section 7) */
	if (call4(NR_msgsnd, id, &two, 65529, 0) != -22)
		return 9;
	if (call3(NR_msgctl, id, IPC_RMID, 0) != 0)
		return 8;
	return 0;
}

void
start(unsigned long* stack)
{
	(void)stack;
	check("shm", shm_check());
	check("sem", sem_check());
	check("msg", msg_check());
	say("ok");
	quit(0);
}
