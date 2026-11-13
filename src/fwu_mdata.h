/*
 * (C) Copyright 2026
 * Amarula Solutions, Dario Binacchi <dario.binacchi@amarulasolutions.com>
 *
 * SPDX-License-Identifier:     LGPL-2.1-or-later
 */

#pragma once

#include <stdint.h>

#define FWU_MDATA_MAX_BANKS_V2 4
#define FWU_MDATA_DESC_OFFSET 0x20

#define FWU_MDATA_IMAGE_ACCEPTED 0x1

#define FWU_MDATA_BANK_ACCEPTED (uint8_t)0xFC
#define FWU_MDATA_BANK_VALID (uint8_t)0xFE
#define FWU_MDATA_BANK_INVALID (uint8_t)0xFF

struct fwu_mdata_guid {
	uint8_t b[16];
} __attribute__((packed));

struct fwu_mdata_image_bank_info {
	struct fwu_mdata_guid image_guid;
	uint32_t accepted;
	uint32_t reserved;
} __attribute__((packed));

struct fwu_mdata_image_entry {
	struct fwu_mdata_guid image_type_guid;
	struct fwu_mdata_guid location_guid;
	struct fwu_mdata_image_bank_info img_bank_info[0];
} __attribute__((packed));

struct fwu_mdata_fw_store_desc {
	uint8_t num_banks;
	uint8_t reserved;
	uint16_t num_images;
	uint16_t img_entry_size;
	uint16_t bank_info_entry_size;
	struct fwu_mdata_image_entry img_entry[0];
} __attribute__((packed));

struct fwu_mdata {
	uint32_t crc32;
	uint32_t version;
	uint32_t active_index;
	uint32_t previous_active_index;
	/* Followed by image entries or fwu_mdata_ext */
} __attribute__((packed));

struct fwu_mdata_ext { /* V2 only */
	uint32_t metadata_size;
	uint16_t desc_offset;
	uint16_t reserved1;
	uint8_t bank_state[FWU_MDATA_MAX_BANKS_V2];
	uint32_t reserved2;
} __attribute__((packed));
