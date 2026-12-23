/*
 * Stand-ins for the two closed security policies user space cannot do without, AMFI and the Sandbox, for xnu-6153.
 * After HakiOS's kern_minimac.c (its privilege table is used as it is). Neither is a security mechanism: every ad hoc
 * signed binary is taken for a platform binary, and every sandbox question is answered "allowed".
 */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/kernel.h>
#include <sys/codesign.h>
#include <sys/errno.h>
#include <sys/priv.h>
#include <sys/proc_internal.h>
#include <sys/ubc_internal.h>
#include <libkern/libkern.h>
#include <libkern/OSAtomic.h>
#include <kern/task.h>
#include <kern/kalloc.h>
#include <security/mac_framework.h>
#include <security/mac_policy.h>

void minimac_policy_init(void);
extern boolean_t IOTaskHasEntitlement(task_t task, const char *entitlement);

static int
miniamfi_vnode_check_signature(__unused struct vnode *vp, __unused struct label *label, __unused cpu_type_t cpu_type,
    struct cs_blob *cs_blob, unsigned int *cs_flags, __unused unsigned int *signer_type, __unused int flags,
    __unused char **fatal_failure_desc, __unused size_t *fatal_failure_desc_len)
{
	if (cs_blob != NULL) {
		*cs_flags |= CS_SIGNED;
		if (*cs_flags & CS_ADHOC) {
			*cs_flags |= CS_PLATFORM_BINARY;
		}
	}
	return 0;
}

#define AMFI_SYSCALL_CHECK_DYLD_POLICY  0x5a    /* { uint64 flags in, uint64 pointer to uint64 flags out } */
#define AMFI_DYLD_OUTPUT_ALLOW_ALL      0x1ffULL

static int
miniamfi_policy_syscall(struct proc *p, int call, user_addr_t arg)
{
	uint64_t args[2], flags = AMFI_DYLD_OUTPUT_ALLOW_ALL;
	int error;

	if (call != AMFI_SYSCALL_CHECK_DYLD_POLICY) {
		printf("miniamfi: request 0x%x of %s[%d] not known\n", call, p->p_comm, p->p_pid);
		return ENOPOLICY;
	}
	error = copyin(arg, args, sizeof(args));
	return error ? error : copyout(&flags, (user_addr_t)args[1], sizeof(flags));
}

static struct mac_policy_ops miniamfi_ops = {
	.mpo_vnode_check_signature = miniamfi_vnode_check_signature,
	.mpo_policy_syscall = miniamfi_policy_syscall,
};
static struct mac_policy_conf miniamfi_conf = {
	.mpc_name = "AMFI", .mpc_fullname = "Apple Mobile File Integrity (stand-in)", .mpc_ops = &miniamfi_ops,
};
static mac_policy_handle_t miniamfi_handle;

/* The Sandbox's requests, by number; pointers and sizes are 64 bits wide in their arguments. */
#define SANDBOX_CHECK                   2
#define SANDBOX_CONTAINER_PATH          4
#define SANDBOX_EXTENSION_ISSUE         5
#define SANDBOX_EXTENSION_CONSUME       6
#define SANDBOX_TOKEN_SIZE              0x3ff0

static int
minisandbox_extension_issue(user_addr_t arg)
{
	uint64_t args[7];       /* class, type, path, flags, buffer, pid, pid version */
	char *text;
	size_t len;
	int error, n;

	if ((error = copyin(arg, args, sizeof(args))) != 0) {
		return error;
	}
	if (args[0] == 0 || args[4] == 0) {
		return EINVAL;
	}
	text = kalloc(SANDBOX_TOKEN_SIZE + 256 + MAXPATHLEN);
	if (text == NULL) {
		return ENOMEM;
	}
	bzero(text, SANDBOX_TOKEN_SIZE + 256 + MAXPATHLEN);
	char *class = text + SANDBOX_TOKEN_SIZE, *path = class + 256;
	error = copyinstr((user_addr_t)args[0], class, 256, &len);
	if (!error && args[2] != 0) {
		error = copyinstr((user_addr_t)args[2], path, MAXPATHLEN, &len);
	}
	if (!error) {
		n = snprintf(text, SANDBOX_TOKEN_SIZE, "0000000000000000000000000000000000000000000000000000000000000000;00;00000000;"
		    "00000000;00000000;%016lx;%s;01;00000000;0000000000000000;%02llx;%s", (unsigned long)strlen(class), class, args[1] & 0xff, path);
		error = (n > 0 && n < SANDBOX_TOKEN_SIZE) ? copyout(text, (user_addr_t)args[4], (size_t)n + 1) : ENAMETOOLONG;
	}
	kfree(text, SANDBOX_TOKEN_SIZE + 256 + MAXPATHLEN);
	return error;
}

static int
minisandbox_policy_syscall(struct proc *p, int call, user_addr_t arg)
{
	static uint64_t seen;
	static SInt32 handles;

	if (call >= 0 && call < 64 && (seen & (1ULL << call)) == 0) {
		seen |= 1ULL << call;
		printf("minisandbox: request %d (first seen from %s[%d])\n", call, p->p_comm, p->p_pid);
	}
	switch (call) {
	case SANDBOX_CHECK: {
		/* the first argument is where the answer goes: 40 bytes, the first 8 not zero for "denied". Its caller fills it with 0xaa. */
		static const char allowed[40];
		uint64_t to;

		return copyin(arg, &to, sizeof(to)) == 0 && to != 0 ? copyout(allowed, (user_addr_t)to, sizeof(allowed)) : 0;
	}
	case 0x1c: {            /* retain a reference by audit token: { pid, pid version, pointer to the reference (8 bytes) } */
		uint64_t args[3], reference = 1;

		return copyin(arg, args, sizeof(args)) == 0 && args[2] != 0 ? copyout(&reference, (user_addr_t)args[2], sizeof(reference)) : 0;
	}
	case SANDBOX_CONTAINER_PATH:
		return ENOENT;          /* no process is in a container */
	case SANDBOX_EXTENSION_ISSUE:
		return minisandbox_extension_issue(arg);
	case SANDBOX_EXTENSION_CONSUME: {
		uint64_t args[3];       /* token, its length, where the handle goes */

		if (copyin(arg, args, sizeof(args)) == 0 && args[2] != 0) {
			int64_t handle = OSIncrementAtomic(&handles) + 1;
			return copyout(&handle, (user_addr_t)args[2], sizeof(handle));
		}
		return 0;
	}
	default:
		return 0;               /* allowed */
	}
}

static const struct {
	int priv;
	const char *entitlement;
} minisandbox_privileges[] = {
	{ PRIV_PROC_UUID_POLICY, "com.apple.private.kernel.uuid-policy" },
	{ PRIV_GLOBAL_PROC_INFO, "com.apple.private.kernel.global-proc-info" },
	{ PRIV_SYSTEM_OVERRIDE, "com.apple.private.kernel.system-override" },
	{ PRIV_HW_DEBUG_DATA, "com.apple.private.kernel.hw-debug-data" },
	{ PRIV_SELECTIVE_FORCED_IDLE, "com.apple.private.kernel.selective-forced-idle" },
	{ PRIV_DARKBOOT, "com.apple.private.kernel.darkboot" },
	{ PRIV_AUDIO_LATENCY, "com.apple.private.kernel.audio_latency" },
	{ PRIV_KTRACE_BACKGROUND, "com.apple.private.kernel.ktrace-background" },
	{ PRIV_SETPRIORITY_DARWIN_ROLE, "com.apple.private.kernel.setpriority-darwin-role" },
	{ PRIV_PACKAGE_EXTENSIONS, "com.apple.private.kernel.set-package-extensions" },
	{ PRIV_TRIM_ACTIVE_FILE, "com.apple.private.apfs.trim-active-file" },
	{ PRIV_PROC_CPUMON_OVERRIDE, "com.apple.private.kernel.override-cpumon" },
	{ PRIV_VM_PRESSURE, "vm-pressure-level" },
	{ PRIV_VM_JETSAM, "com.apple.private.kernel.jetsam" },
	{ PRIV_NET_PRIVILEGED_TRAFFIC_CLASS, "com.apple.private.network.privileged-traffic-class" },
	{ PRIV_NET_PRIVILEGED_SOCKET_DELEGATE, "com.apple.private.network.socket-delegate" },
	{ PRIV_NET_INTERFACE_CONTROL, "com.apple.private.network.interface-control" },
	{ PRIV_NET_PRIVILEGED_NETWORK_STATISTICS, "com.apple.private.network.statistics" },
	{ PRIV_NET_PRIVILEGED_NECP_POLICIES, "com.apple.private.necp.policies" },
	{ PRIV_NET_RESTRICTED_AWDL, "com.apple.private.network.awdl.restricted" },
	{ PRIV_NET_QOSMARKING_POLICY_OVERRIDE, "com.apple.private.network.qos-marking-policy-override" },
	{ PRIV_NET_RESTRICTED_MULTIPATH_EXTENDED, "com.apple.developer.networking.multipath_extended" },
	{ PRIV_NET_RESTRICTED_ROUTE_NC_READ, "com.apple.developer.networking.route_nc_read" },
	{ PRIV_NET_VALIDATED_RESOLVER, "com.apple.private.validated-resolver" },
	{ PRIV_NET_CUSTOM_PROTOCOL, "com.apple.developer.networking.custom-protocol" },
	{ PRIV_NET_PRIVILEGED_NECP_DROP_ALL_BYPASS, "com.apple.private.necp.drop_all_bypass" },
	{ PRIV_NET_PRIVILEGED_IPSEC_WAKE_PACKET, "com.apple.private.network.ipsec-wake-packet" },
	{ PRIV_NETINET_RESERVEDPORT, "com.apple.private.network.reserved-port" },
	{ PRIV_NETINET_TCP_KA_OFFLOAD, "com.apple.developer.networking.tcp_ka_offload" },
	{ PRIV_VFS_OPEN_BY_ID, "com.apple.private.vfs.open-by-id" },
	{ PRIV_VFS_MOVE_DATA_EXTENTS, "com.apple.private.vfs.move-data-extents" },
	{ PRIV_VFS_SNAPSHOT, "com.apple.private.vfs.snapshot" },
	{ PRIV_VFS_DATALESS_RESOLVER, "com.apple.private.vfs.dataless-resolver" },
};

static int
minisandbox_priv_grant(__unused kauth_cred_t cred, int priv)
{
	if (priv == PRIV_WORK_INTERVAL) {
		return 0;
	}
	for (unsigned i = 0; i < sizeof(minisandbox_privileges) / sizeof(minisandbox_privileges[0]); i++) {
		if (minisandbox_privileges[i].priv == priv) {
			return IOTaskHasEntitlement(current_task(), minisandbox_privileges[i].entitlement) ? 0 : EPERM;
		}
	}
	return EPERM;
}

static struct mac_policy_ops minisandbox_ops = {
	.mpo_policy_syscall = minisandbox_policy_syscall,
	.mpo_priv_grant = minisandbox_priv_grant,
};
static struct mac_policy_conf minisandbox_conf = {
	.mpc_name = "Sandbox", .mpc_fullname = "Seatbelt sandbox policy (stand-in)", .mpc_ops = &minisandbox_ops,
};
static mac_policy_handle_t minisandbox_handle;

void
minimac_policy_init(void)
{
	mac_policy_register(&miniamfi_conf, &miniamfi_handle, NULL);
	mac_policy_register(&minisandbox_conf, &minisandbox_handle, NULL);
}
