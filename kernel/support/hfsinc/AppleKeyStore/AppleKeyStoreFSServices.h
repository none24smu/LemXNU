#pragma once
/* the types of Apple's closed key store that hfs_iokit.h names; not used without CONFIG_PROTECT */
typedef void *aks_cred_t; typedef void *aks_raw_key_t; typedef void *aks_wrapped_key_t; typedef unsigned aks_cred_s;
typedef unsigned int lemx_cp_key_class_t;
#define cp_key_class_t lemx_cp_key_class_t
typedef struct { int (*unwrap_key)(aks_cred_t, const aks_wrapped_key_t, aks_raw_key_t);
	int (*rewrap_key)(aks_cred_t, cp_key_class_t, const aks_wrapped_key_t, aks_wrapped_key_t);
	int (*new_key)(aks_cred_t, cp_key_class_t, aks_raw_key_t, aks_wrapped_key_t);
	int (*backup_key)(aks_cred_t, const aks_wrapped_key_t, aks_wrapped_key_t); } aks_file_system_key_services_t;
#define kAKSFileSystemKeyServices "AKSFileSystemKeyServices"
