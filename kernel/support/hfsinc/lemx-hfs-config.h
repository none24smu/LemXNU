/* HFS+ built into the kernel: no content protection (there is no key store), compression by the kernel's decmpfs */
#ifndef _hfs_config_
#define _hfs_config_
#include <TargetConditionals.h>
#define HFS_COMPRESSION 1
#define FIFO 1
#define QUOTA 0
#define CONFIG_PROTECT 0
#define CONFIG_SECLUDED_RENAME 1
#define NAMEDSTREAMS 0
#define CONFIG_HFS_DIRLINK 1
#define CONFIG_SEARCHFS 0
#endif
