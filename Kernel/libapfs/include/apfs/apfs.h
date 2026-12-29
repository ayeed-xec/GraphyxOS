/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef APFS_H
#define APFS_H

#include <apfs/btree.h>
#include <apfs/byteorder.h>
#include <apfs/disk.h>
#include <apfs/fletcher.h>
#include <apfs/fs.h>
#include <apfs/hash.h>
#include <apfs/host.h>
#include <apfs/nx.h>
#include <apfs/omap.h>
#include <apfs/types.h>
#include <apfs/unicode.h>

#define APFS_ERR_OK 0
#define APFS_ERR_IO (-1)
#define APFS_ERR_CKSUM (-2)
#define APFS_ERR_TYPE (-3)
#define APFS_ERR_BOUNDS (-4)
#define APFS_ERR_INVAL (-5)
#define APFS_ERR_NOMEM (-6)
#define APFS_ERR_NOTFOUND (-7)
#define APFS_ERR_UNSUPPORTED (-8)
#define APFS_ERR_MAGIC (-9)
#define APFS_ERR_CORRUPT (-10)
#define APFS_ERR_OVERFLOW (-11)
#define APFS_ERR_NOSPACE (-12)
#define APFS_ERR_KEYORDER (-13)
#define APFS_ERR_NAMETOOLONG (-14)

#endif
