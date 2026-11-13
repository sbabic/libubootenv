/*
 * (C) Copyright 2026
 * Amarula Solutions, Dario Binacchi <dario.binacchi@amarulasolutions.com>
 *
 * SPDX-License-Identifier:     LGPL-2.1-or-later
 */

/**
 * @file fwu_mdata.c
 *
 * @brief Storage format for Arm FWU metadata
 *
 * The binary metadata is exposed as a fixed set of variables, so that
 * the same get / set / store API used for the U-Boot environment can
 * switch the active bank. Fields that are not mapped to a variable
 * (vendor data, reserved fields) are preserved untouched.
 */

#include <endian.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "uboot_private.h"

#define FWU_MDATA_MAX_BANKS_V2 4
#define FWU_MDATA_DESC_OFFSET 0x20

#define FWU_MDATA_IMAGE_ACCEPTED 0x1

#define FWU_MDATA_BANK_ACCEPTED (uint8_t)0xFC
#define FWU_MDATA_BANK_VALID (uint8_t)0xFE
#define FWU_MDATA_BANK_INVALID (uint8_t)0xFF

#define FWU_MDATA_VAR_LENGTH 64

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

struct fwu_mdata_layout {
	uint8_t num_banks;
	uint16_t num_images;
};

struct fwu_mdata_info {
	uint32_t version;
	struct fwu_mdata_layout layout;
};

static const struct {
	uint8_t id;
	const char *name;
} fwu_mdata_bank_states[] = {
	{ FWU_MDATA_BANK_ACCEPTED, "accepted" },
	{ FWU_MDATA_BANK_VALID, "valid" },
	{ FWU_MDATA_BANK_INVALID, "invalid" },
	{ 0, NULL },
};

static bool fwu_mdata_valid_version(uint32_t version)
{
	return (version == 1 || version == 2);
}

static inline size_t fwu_mdata_v2_additional_offset(void)
{
	return sizeof(struct fwu_mdata_ext) +
	       sizeof(struct fwu_mdata_fw_store_desc);
}

static inline size_t fwu_mdata_ext_offset(void)
{
	return sizeof(struct fwu_mdata);
}

static inline struct fwu_mdata_ext *fwu_mdata_to_ext(void *data)
{
	size_t offset;

	offset = fwu_mdata_ext_offset();
	return (struct fwu_mdata_ext *)((uint8_t *)data + offset);
}

static inline size_t fwu_mdata_fw_store_desc_offset(void)
{
	return sizeof(struct fwu_mdata) + sizeof(struct fwu_mdata_ext);
}

static inline struct fwu_mdata_fw_store_desc *
fwu_mdata_to_fw_store_desc(void *data)
{
	size_t offset;

	offset = fwu_mdata_fw_store_desc_offset();
	return (struct fwu_mdata_fw_store_desc *)((uint8_t *)data + offset);
}

static inline size_t
fwu_mdata_image_entry_offset(const struct fwu_mdata_info *info,
			     uint16_t image_idx)
{
	uint8_t num_banks = info->layout.num_banks;
	size_t offset;

	offset = sizeof(struct fwu_mdata) +
		 (sizeof(struct fwu_mdata_image_entry) +
		  sizeof(struct fwu_mdata_image_bank_info) * num_banks) *
			 image_idx;

	if (info->version == 2)
		offset += fwu_mdata_v2_additional_offset();

	return offset;
}

static inline size_t
fwu_mdata_bank_info_offset(const struct fwu_mdata_info *info,
			   uint16_t image_idx, uint8_t bank_idx)
{
	uint8_t num_banks = info->layout.num_banks;
	size_t offset;

	offset = sizeof(struct fwu_mdata) +
		 (sizeof(struct fwu_mdata_image_entry) +
		  sizeof(struct fwu_mdata_image_bank_info) * num_banks) *
			 image_idx +
		 sizeof(struct fwu_mdata_image_entry) +
		 sizeof(struct fwu_mdata_image_bank_info) * bank_idx;

	if (info->version == 2)
		offset += fwu_mdata_v2_additional_offset();

	return offset;
}

static inline struct fwu_mdata_image_bank_info *
fwu_mdata_to_bank_info(void *data, const struct fwu_mdata_info *info,
		       uint16_t image_idx, uint8_t bank_idx)
{
	size_t offset;

	offset = fwu_mdata_bank_info_offset(info, image_idx, bank_idx);
	return (struct fwu_mdata_image_bank_info *)((uint8_t *)data + offset);
}

static int fwu_mdata_get_info(struct uboot_ctx *ctx, void *data,
			      struct fwu_mdata_info *info)
{
	struct fwu_mdata *mdata = data;

	info->version = le32toh(mdata->version);
	if (!fwu_mdata_valid_version(info->version))
		return -EPROTONOSUPPORT;

	if (info->version == 1) {
		/* The layout of version 1 is given by the configuration */
		if (!ctx->num_banks || ctx->num_banks > UINT8_MAX ||
		    !ctx->num_images || ctx->num_images > UINT16_MAX)
			return -EINVAL;

		info->layout.num_banks = ctx->num_banks;
		info->layout.num_images = ctx->num_images;
	} else {
		struct fwu_mdata_fw_store_desc *desc;

		desc = fwu_mdata_to_fw_store_desc(data);
		info->layout.num_banks = desc->num_banks;
		info->layout.num_images = le16toh(desc->num_images);
	}

	return 0;
}

static size_t fwu_mdata_get_size(void *data, const struct fwu_mdata_info *info)
{
	struct fwu_mdata_ext *mdata_ext;

	if (info->version == 1)
		return fwu_mdata_image_entry_offset(info,
						    info->layout.num_images);

	mdata_ext = fwu_mdata_to_ext(data);
	return le32toh(mdata_ext->metadata_size);
}

static uint32_t fwu_mdata_crc32(void *data, size_t size)
{
	struct fwu_mdata *mdata = data;

	return crc32(0, (const uint8_t *)&mdata->version,
		     size - sizeof(uint32_t));
}

static bool fwu_mdata_valid_header(struct uboot_ctx *ctx, void *data)
{
	struct fwu_mdata *mdata = data;
	struct fwu_mdata_ext *mdata_ext;
	uint32_t version, size;
	size_t min_size;

	version = le32toh(mdata->version);
	if (!fwu_mdata_valid_version(version))
		return false;

	if (version == 1)
		return true;

	min_size = fwu_mdata_fw_store_desc_offset() +
		   sizeof(struct fwu_mdata_fw_store_desc);
	if (ctx->size < min_size)
		return false;

	/* The descriptor is required, right after the header */
	mdata_ext = fwu_mdata_to_ext(data);
	if (le16toh(mdata_ext->desc_offset) != FWU_MDATA_DESC_OFFSET)
		return false;

	size = le32toh(mdata_ext->metadata_size);

	return size >= min_size && size <= ctx->size;
}

static bool fwu_mdata_valid_crc(struct uboot_ctx *ctx, void *data,
				const struct fwu_mdata_info *info)
{
	struct fwu_mdata *mdata = data;
	size_t size;

	size = fwu_mdata_get_size(data, info);
	if (size > ctx->size)
		return false;

	return le32toh(mdata->crc32) == fwu_mdata_crc32(data, size);
}

static bool fwu_mdata_valid_desc(struct uboot_ctx *ctx, void *data,
				 const struct fwu_mdata_info *info)
{
	struct fwu_mdata *mdata = data;
	size_t size;

	if (info->version == 2) {
		struct fwu_mdata_fw_store_desc *desc;
		uint16_t bank_info_size;

		/* Entry sizes must match the specification */
		desc = fwu_mdata_to_fw_store_desc(data);
		bank_info_size = le16toh(desc->bank_info_entry_size);
		if (!desc->num_banks ||
		    desc->num_banks > FWU_MDATA_MAX_BANKS_V2 ||
		    bank_info_size !=
			    sizeof(struct fwu_mdata_image_bank_info) ||
		    le16toh(desc->img_entry_size) !=
			    sizeof(struct fwu_mdata_image_entry) +
			    desc->num_banks * bank_info_size)
			return false;

		/* The layout in the configuration is optional but must match */
		if ((ctx->num_banks && ctx->num_banks != desc->num_banks) ||
		    (ctx->num_images &&
		     ctx->num_images != info->layout.num_images))
			return false;
	}

	/* A copy with an index out of range is not used */
	if (le32toh(mdata->active_index) >= info->layout.num_banks ||
	    le32toh(mdata->previous_active_index) >= info->layout.num_banks)
		return false;

	size = fwu_mdata_image_entry_offset(info, info->layout.num_images);

	return size <= fwu_mdata_get_size(data, info);
}

static bool fwu_mdata_valid_bank_state(uint8_t state)
{
	for (int i = 0; fwu_mdata_bank_states[i].name; i++) {
		if (state == fwu_mdata_bank_states[i].id)
			return true;
	}

	return false;
}

static const char *fwu_mdata_bank_state_to_string(uint8_t state)
{
	for (int i = 0; fwu_mdata_bank_states[i].name; i++) {
		if (state == fwu_mdata_bank_states[i].id)
			return fwu_mdata_bank_states[i].name;
	}

	return "unknown";
}

static void fwu_mdata_bank_state_name(char *name, size_t size,
				      unsigned int bank)
{
	snprintf(name, size, "bank%u_state", bank);
}

static int fwu_mdata_bank_state_from_string(const char *name, uint8_t *state)
{
	for (int i = 0; fwu_mdata_bank_states[i].name; i++) {
		if (strcmp(fwu_mdata_bank_states[i].name, name))
			continue;

		*state = fwu_mdata_bank_states[i].id;
		return 0;
	}

	return -EINVAL;
}

static int fwu_mdata_set_active_index(void *data,
				      const struct fwu_mdata_info *info,
				      uint32_t bank)
{
	struct fwu_mdata *mdata = data;

	if (bank >= info->layout.num_banks)
		return -EINVAL;

	mdata->active_index = htole32(bank);

	return 0;
}

static int fwu_mdata_set_previous_index(void *data,
					const struct fwu_mdata_info *info,
					uint32_t bank)
{
	struct fwu_mdata *mdata = data;

	if (bank >= info->layout.num_banks)
		return -EINVAL;

	mdata->previous_active_index = htole32(bank);

	return 0;
}

static int fwu_mdata_set_image_accepted(void *data,
					const struct fwu_mdata_info *info,
					uint16_t image_idx, uint8_t bank_idx,
					bool accept)
{
	struct fwu_mdata_image_bank_info *bank;
	uint32_t accepted;

	if (image_idx >= info->layout.num_images ||
	    bank_idx >= info->layout.num_banks)
		return -EINVAL;

	bank = fwu_mdata_to_bank_info(data, info, image_idx, bank_idx);
	accepted = le32toh(bank->accepted);

	if (accept == (accepted & FWU_MDATA_IMAGE_ACCEPTED))
		return 0;

	if (accept) {
		bank->accepted = htole32(accepted | FWU_MDATA_IMAGE_ACCEPTED);
	} else {
		bank->accepted = htole32(accepted & ~FWU_MDATA_IMAGE_ACCEPTED);

		/*
		 * According to the specification, bank_state[index] must be
		 * set to invalid before any content of img_bank_info[index]
		 * is overwritten.
		 */
		if (info->version == 2) {
			struct fwu_mdata_ext *mdata_ext;

			mdata_ext = fwu_mdata_to_ext(data);
			mdata_ext->bank_state[bank_idx] =
				FWU_MDATA_BANK_INVALID;
		}
	}

	return 0;
}

static uint8_t fwu_mdata_get_bank_state(void *data,
					const struct fwu_mdata_info *info,
					uint8_t bank_idx)
{
	struct fwu_mdata_image_bank_info *bank;
	struct fwu_mdata_ext *mdata_ext;
	int i;

	if (info->version == 2) {
		mdata_ext = fwu_mdata_to_ext(data);
		return mdata_ext->bank_state[bank_idx];
	}

	/* In version 1 a bank is accepted when all its images are */
	for (i = 0; i < info->layout.num_images; i++) {
		bank = fwu_mdata_to_bank_info(data, info, i, bank_idx);
		if (!(le32toh(bank->accepted) & FWU_MDATA_IMAGE_ACCEPTED))
			return FWU_MDATA_BANK_VALID;
	}

	return FWU_MDATA_BANK_ACCEPTED;
}

static int fwu_mdata_set_bank_state(void *data,
				    const struct fwu_mdata_info *info,
				    uint32_t bank_idx, uint8_t state)
{
	struct fwu_mdata_ext *mdata_ext;
	bool accept;
	int ret;
	int i;

	if (!fwu_mdata_valid_bank_state(state))
		return -EINVAL;

	if (bank_idx >= info->layout.num_banks)
		return -EINVAL;

	if (info->version == 1 && state == FWU_MDATA_BANK_INVALID)
		return -ENOTSUP;

	accept = state == FWU_MDATA_BANK_ACCEPTED;
	for (i = 0; i < info->layout.num_images; i++) {
		ret = fwu_mdata_set_image_accepted(data, info, i, bank_idx,
						   accept);
		if (ret)
			return ret;
	}

	if (info->version == 2) {
		mdata_ext = fwu_mdata_to_ext(data);
		mdata_ext->bank_state[bank_idx] = state;
	}

	return 0;
}

static int fwu_mdata_add_var(struct uboot_ctx *ctx,
			     const struct env_helpers *h,
			     const char *name, const char *value,
			     type_attribute type)
{
	struct var_entry validate = {
		.type = type,
		.access = ACCESS_ATTR_ANY,
	};

	return h->set_env(ctx, name, value, &validate);
}

/*
 * Only the fields that select the bank to be booted are exposed as
 * variables
 */
static int fwu_mdata_to_varlist(struct uboot_ctx *ctx,
				const struct env_helpers *h)
{
	struct fwu_mdata *mdata = ctx->raw;
	char name[FWU_MDATA_VAR_LENGTH], value[FWU_MDATA_VAR_LENGTH];
	struct fwu_mdata_info info;
	unsigned int bank;
	uint8_t state;
	int ret;

	ret = fwu_mdata_get_info(ctx, ctx->raw, &info);
	if (ret)
		return ret;

	snprintf(value, sizeof(value), "%u", le32toh(mdata->active_index));
	ret = fwu_mdata_add_var(ctx, h, "active_index", value,
				TYPE_ATTR_DECIMAL);
	if (ret)
		return ret;

	snprintf(value, sizeof(value), "%u",
		 le32toh(mdata->previous_active_index));
	ret = fwu_mdata_add_var(ctx, h, "previous_active_index", value,
				TYPE_ATTR_DECIMAL);
	if (ret)
		return ret;

	for (bank = 0; bank < info.layout.num_banks; bank++) {
		state = fwu_mdata_get_bank_state(ctx->raw, &info, bank);
		fwu_mdata_bank_state_name(name, sizeof(name), bank);
		ret = fwu_mdata_add_var(ctx, h, name,
					fwu_mdata_bank_state_to_string(state),
					TYPE_ATTR_STRING);
		if (ret)
			return ret;
	}

	return 0;
}

static int __fwu_mdata_get_value(const char *str, unsigned long *value)
{
	unsigned long val;
	char *end;

	errno = 0;
	val = strtoul(str, &end, 10);
	if (errno || *end || val > UINT32_MAX)
		return -EINVAL;

	*value = val;
	return 0;
}

static int fwu_mdata_get_value(struct uboot_ctx *ctx,
			       const struct env_helpers *h,
			       const char *name, unsigned long *value)
{
	struct var_entry *entry;

	entry = h->get_env(&ctx->varlist, name);
	if (!entry)
		return -EINVAL;

	return __fwu_mdata_get_value(entry->value, value);
}

static int fwu_mdata_from_varlist(struct uboot_ctx *ctx,
				  const struct env_helpers *h, void *data)
{
	char name[FWU_MDATA_VAR_LENGTH];
	struct fwu_mdata_info info;
	struct var_entry *entry;
	unsigned int bank;
	unsigned long val;
	uint8_t state;
	int ret;

	ret = fwu_mdata_get_info(ctx, data, &info);
	if (ret)
		return ret;

	ret = fwu_mdata_get_value(ctx, h, "active_index", &val);
	if (ret)
		return ret;

	ret = fwu_mdata_set_active_index(data, &info, val);
	if (ret)
		return ret;

	ret = fwu_mdata_get_value(ctx, h, "previous_active_index", &val);
	if (ret)
		return ret;

	ret = fwu_mdata_set_previous_index(data, &info, val);
	if (ret)
		return ret;

	for (bank = 0; bank < info.layout.num_banks; bank++) {
		fwu_mdata_bank_state_name(name, sizeof(name), bank);
		entry = h->get_env(&ctx->varlist, name);
		if (!entry)
			return -EINVAL;

		ret = fwu_mdata_bank_state_from_string(entry->value, &state);
		if (ret)
			return ret;

		/* Setting a state also changes the images */
		if (state == fwu_mdata_get_bank_state(data, &info, bank))
			continue;

		ret = fwu_mdata_set_bank_state(data, &info, bank, state);
		if (ret)
			return ret;
	}

	return 0;
}

static int fwu_mdata_load(struct uboot_ctx *ctx, const struct env_helpers *h)
{
	void *buf[2] = { NULL, NULL };
	int copies = ctx->redundant ? 2 : 1;
	struct fwu_mdata_info info;
	int i, current = -1;
	int ret = -ENODATA;
	int err;

	ctx->valid = false;

	if (ctx->size < sizeof(struct fwu_mdata))
		return -EINVAL;

	for (i = 0; i < copies; i++) {
		buf[i] = malloc(ctx->size);
		if (!buf[i]) {
			ret = -ENOMEM;
			goto out;
		}

		if (h->read(ctx, i, buf[i]) != ctx->size)
			continue;

		if (!fwu_mdata_valid_header(ctx, buf[i]))
			continue;

		err = fwu_mdata_get_info(ctx, buf[i], &info);
		if (err) {
			ret = err;
			continue;
		}

		if (!fwu_mdata_valid_crc(ctx, buf[i], &info))
			continue;

		if (!fwu_mdata_valid_desc(ctx, buf[i], &info)) {
			ret = -EINVAL;
			continue;
		}

		current = i;
		break;
	}

	if (current < 0)
		goto out;

	ctx->current = current;
	ctx->raw = buf[current];
	buf[current] = NULL;

	ret = fwu_mdata_to_varlist(ctx, h);
	if (!ret)
		ctx->valid = true;

out:
	free(buf[0]);
	free(buf[1]);
	return ret;
}

static int fwu_mdata_store(struct uboot_ctx *ctx, const struct env_helpers *h)
{
	struct fwu_mdata *mdata;
	struct fwu_mdata_info info;
	int copies = ctx->redundant ? 2 : 1;
	size_t size;
	void *data;
	int i, ret;

	if (!ctx->valid || !ctx->raw)
		return -ENODATA;

	data = malloc(ctx->size);
	if (!data)
		return -ENOMEM;
	memcpy(data, ctx->raw, ctx->size);

	ret = fwu_mdata_from_varlist(ctx, h, data);
	if (ret)
		goto out;

	ret = fwu_mdata_get_info(ctx, data, &info);
	if (ret)
		goto out;

	mdata = data;
	size = fwu_mdata_get_size(data, &info);
	mdata->crc32 = htole32(fwu_mdata_crc32(data, size));

	/* Always write all copies, so that a stale copy is also repaired */
	for (i = 0; i < copies; i++) {
		if (h->write(ctx, i, data) != ctx->size) {
			ret = -EIO;
			goto out;
		}
	}

	memcpy(ctx->raw, data, ctx->size);

out:
	free(data);
	return ret;
}

static int fwu_mdata_validate(struct uboot_ctx *ctx, const char *varname,
			      const char *value)
{
	char name[FWU_MDATA_VAR_LENGTH];
	struct fwu_mdata_info info;
	unsigned long index;
	unsigned int bank;
	uint8_t state;
	int ret;

	if (!ctx->valid || !ctx->raw)
		return -ENODATA;

	ret = fwu_mdata_get_info(ctx, ctx->raw, &info);
	if (ret)
		return ret;

	if (!strcmp(varname, "active_index") ||
	    !strcmp(varname, "previous_active_index")) {
		ret = __fwu_mdata_get_value(value, &index);
		if (ret)
			return ret;

		return index < info.layout.num_banks ? 0 : -EINVAL;
	}

	for (bank = 0; bank < info.layout.num_banks; bank++) {
		fwu_mdata_bank_state_name(name, sizeof(name), bank);
		if (!strcmp(varname, name))
			break;
	}

	if (bank == info.layout.num_banks)
		return -EINVAL;

	ret = fwu_mdata_bank_state_from_string(value, &state);
	if (ret)
		return ret;

	if (info.version == 1 && state == FWU_MDATA_BANK_INVALID)
		return -ENOTSUP;

	return 0;
}

const struct env_storage fwu_mdata_storage = {
	.load = fwu_mdata_load,
	.store = fwu_mdata_store,
	.validate = fwu_mdata_validate,
	.fixed_varlist = true,
};
