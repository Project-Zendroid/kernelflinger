/*
 * Copyright (c) 2026, Zendroid
 * All rights reserved.
 *
 * Zendroid 16 installer V2: plain text user interface.
 *
 * Only the UEFI simple text console is used: no graphical mode, no timeout
 * and no automatic confirmation.
 */

#include <efi.h>
#include <efilib.h>
#include <lib.h>
#include <log.h>

#include "installer_plan.h"
#include "installer_menu.h"

#define ATTR_TITLE	(EFI_LIGHTCYAN | EFI_BACKGROUND_BLACK)
#define ATTR_NORMAL	(EFI_WHITE | EFI_BACKGROUND_BLACK)
#define ATTR_OK		(EFI_GREEN | EFI_BACKGROUND_BLACK)
#define ATTR_DIM	(EFI_LIGHTGRAY | EFI_BACKGROUND_BLACK)
#define ATTR_DANGER	(EFI_LIGHTRED | EFI_BACKGROUND_BLACK)
#define ATTR_HINT	(EFI_YELLOW | EFI_BACKGROUND_BLACK)

#define MENU_LINE_LEN	256

static EFI_GUID GUID_MSR = {
	0xE3C9E316, 0x0B5C, 0x4DB8,
	{ 0x81, 0x7D, 0xF9, 0x2D, 0xF0, 0x02, 0x15, 0xAE }
};
static EFI_GUID GUID_MS_DATA = {
	0xEBD0A0A2, 0xB9E5, 0x4433,
	{ 0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7 }
};
static EFI_GUID GUID_WIN_RECOVERY = {
	0xDE94BBA4, 0x06D1, 0x4D40,
	{ 0xA1, 0x6A, 0xBF, 0xD5, 0x01, 0x79, 0xD6, 0xAC }
};
static EFI_GUID GUID_LINUX = {
	0x0FC63DAF, 0x8483, 0x4772,
	{ 0x8E, 0x79, 0x3D, 0x69, 0xD8, 0x47, 0x7D, 0xE4 }
};
static EFI_GUID GUID_LINUX_LVM = {
	0xE6D6D379, 0xF507, 0x44C2,
	{ 0xA2, 0x3C, 0x23, 0x8F, 0x2A, 0x3D, 0xF9, 0x28 }
};

static void set_attr(UINTN attr)
{
	uefi_call_wrapper(ST->ConOut->SetAttribute, 2, ST->ConOut, attr);
}

static void print_line(const CHAR8 *fmt, ...)
{
	CHAR8 buf[MENU_LINE_LEN];
	va_list args;

	va_start(args, fmt);
	if (efi_vsnprintf(buf, sizeof(buf), fmt, args) < 0) {
		va_end(args);
		return;
	}
	va_end(args);

	Print(L"%a\n", buf);
}

static void format_size(UINT64 bytes, CHAR8 *buf, UINTN size)
{
	UINT64 mib = bytes / INSTALLER_MIB;

	if (mib >= 1024)
		efi_snprintf(buf, size, (CHAR8 *)"%ld.%02ld GiB",
			     (INT64)(mib / 1024),
			     (INT64)(((mib % 1024) * 100) / 1024));
	else
		efi_snprintf(buf, size, (CHAR8 *)"%ld MiB", (INT64)mib);
}

static const CHAR8 *partition_type_name(EFI_GUID *type)
{
	if (!CompareGuid(type, &EfiPartTypeSystemPartitionGuid))
		return "EFI System";
	if (!CompareGuid(type, &GUID_MSR))
		return "Microsoft Reserved";
	if (!CompareGuid(type, &GUID_MS_DATA))
		return "Microsoft Data";
	if (!CompareGuid(type, &GUID_WIN_RECOVERY))
		return "Windows Recovery";
	if (!CompareGuid(type, &GUID_LINUX))
		return "Linux";
	if (!CompareGuid(type, &GUID_LINUX_LVM))
		return "Linux LVM";

	return "Unknown";
}

static UINTN used_entry_count(const struct installer_disk *disk)
{
	UINTN i, nb = 0;

	if (!disk->entries)
		return 0;

	for (i = 0; i < disk->nb_entries; i++)
		if (CompareGuid(&disk->entries[i].type, &NullGuid))
			nb++;

	return nb;
}

static void print_disk_identity(const struct installer_disk *disk)
{
	CHAR8 size[MENU_LINE_LEN];

	format_size(disk->capacity_bytes, size, sizeof(size));

	print_line((CHAR8 *)" Target Disk  : NVMe  %a  (S/N ...%a)",
		   disk->model[0] ? disk->model : (CHAR8 *)"(unknown model)",
		   disk->serial[0] ? disk->serial : (CHAR8 *)"????");
	print_line((CHAR8 *)" Capacity     : %a", size);
}

EFI_STATUS installer_menu_init(void)
{
	uefi_call_wrapper(ST->ConOut->Reset, 2, ST->ConOut, FALSE);
	set_attr(ATTR_NORMAL);
	uefi_call_wrapper(ST->ConOut->EnableCursor, 2, ST->ConOut, TRUE);
	uefi_call_wrapper(ST->ConIn->Reset, 2, ST->ConIn, FALSE);

	return EFI_SUCCESS;
}

/* Drain every stale event and let a held key repeat settle. */
void installer_menu_begin_screen(void)
{
	EFI_INPUT_KEY key;
	UINTN i;

	uefi_call_wrapper(ST->ConOut->ClearScreen, 1, ST->ConOut);
	set_attr(ATTR_NORMAL);

	for (i = 0; i < 64; i++)
		if (uefi_call_wrapper(ST->ConIn->ReadKeyStroke, 2,
				      ST->ConIn, &key) != EFI_SUCCESS)
			break;

	uefi_call_wrapper(BS->Stall, 1, 100 * 1000);

	for (i = 0; i < 64; i++)
		if (uefi_call_wrapper(ST->ConIn->ReadKeyStroke, 2,
				      ST->ConIn, &key) != EFI_SUCCESS)
			break;
}

EFI_STATUS installer_menu_wait_key(struct installer_key *key)
{
	EFI_STATUS ret;
	EFI_INPUT_KEY input;
	UINTN index;

	if (!key)
		return EFI_INVALID_PARAMETER;

	memset_s(key, sizeof(*key), 0, sizeof(*key));

	for (;;) {
		ret = uefi_call_wrapper(BS->WaitForEvent, 3, 1,
					&ST->ConIn->WaitForKey, &index);
		if (EFI_ERROR(ret)) {
			/* Never spin on a broken input protocol. */
			uefi_call_wrapper(BS->Stall, 1, 200 * 1000);
			return ret;
		}

		ret = uefi_call_wrapper(ST->ConIn->ReadKeyStroke, 2,
					ST->ConIn, &input);
		if (ret == EFI_NOT_READY)
			continue;

		if (EFI_ERROR(ret)) {
			/* Try to recover the input protocol once, but never
			   treat a failure as a confirmation. */
			uefi_call_wrapper(ST->ConIn->Reset, 2, ST->ConIn, FALSE);
			return ret;
		}

		key->valid = TRUE;
		key->ch = input.UnicodeChar;

		if (input.ScanCode == SCAN_ESC)
			key->escape = TRUE;
		else if (input.ScanCode == SCAN_PAGE_UP)
			key->page_up = TRUE;
		else if (input.ScanCode == SCAN_PAGE_DOWN)
			key->page_down = TRUE;

		if (input.UnicodeChar == CHAR_CARRIAGE_RETURN)
			key->enter = TRUE;
		else if (input.UnicodeChar == CHAR_BACKSPACE)
			key->backspace = TRUE;

		return EFI_SUCCESS;
	}
}

EFI_STATUS installer_menu_read_line(CHAR16 *buf, UINTN size, BOOLEAN *escape)
{
	UINTN len = 0;
	struct installer_key key;
	EFI_STATUS ret;

	if (!buf || size < 2)
		return EFI_INVALID_PARAMETER;

	buf[0] = L'\0';

	if (escape)
		*escape = FALSE;

	for (;;) {
		ret = installer_menu_wait_key(&key);
		if (EFI_ERROR(ret))
			return ret;

		if (key.escape) {
			if (escape)
				*escape = TRUE;
			return EFI_SUCCESS;
		}

		if (key.enter)
			return EFI_SUCCESS;

		if (key.backspace) {
			if (len) {
				len--;
				buf[len] = L'\0';
				Print(L"\b \b");
			}
			continue;
		}

		if (key.ch >= 0x20 && key.ch < 0x7F && len + 1 < size) {
			buf[len++] = key.ch;
			buf[len] = L'\0';
			Print(L"%c", (UINTN)key.ch);
		}
	}
}

EFI_STATUS installer_menu_read_number(UINTN *value, BOOLEAN *escape)
{
	CHAR16 buf[16];
	EFI_STATUS ret;
	UINTN i, res = 0;

	if (!value)
		return EFI_INVALID_PARAMETER;

	if (escape)
		*escape = FALSE;

	ret = installer_menu_read_line(buf, ARRAY_SIZE(buf), escape);
	if (EFI_ERROR(ret))
		return ret;

	if (escape && *escape)
		return EFI_SUCCESS;

	if (!buf[0])
		return EFI_INVALID_PARAMETER;

	for (i = 0; buf[i]; i++) {
		if (buf[i] < L'0' || buf[i] > L'9')
			return EFI_INVALID_PARAMETER;

		res = res * 10 + (UINTN)(buf[i] - L'0');
	}

	*value = res;

	return EFI_SUCCESS;
}

static void print_header(const CHAR8 *title, const CHAR8 *subtitle)
{
	set_attr(ATTR_TITLE);
	print_line((CHAR8 *)"============================================================");
	print_line((CHAR8 *)"                   %a", title);
	if (subtitle)
		print_line((CHAR8 *)"                    %a", subtitle);
	print_line((CHAR8 *)"============================================================");
	set_attr(ATTR_NORMAL);
}

void installer_menu_show_no_disk(BOOLEAN have_candidates)
{
	print_header((CHAR8 *)"Zendroid 16 Installer", (CHAR8 *)"Select an NVMe Disk");

	set_attr(ATTR_DANGER);
	print_line((CHAR8 *)" %a", have_candidates ?
		   (CHAR8 *)"No disk selected." :
		   (CHAR8 *)"No eligible NVMe disk found.");
	set_attr(ATTR_NORMAL);
	print_line((CHAR8 *)"");
	print_line((CHAR8 *)" Only internal NVMe disks can be installed to.");

	set_attr(ATTR_HINT);
	print_line((CHAR8 *)"");
	print_line((CHAR8 *)" [D] Select Disk       [R] Rescan Disks       [ESC] Exit and Reboot");
	print_line((CHAR8 *)" Select an option: ");
	set_attr(ATTR_NORMAL);
}

void installer_menu_show_disks(const struct installer_disk *disks, UINTN nb)
{
	UINTN i;
	CHAR8 size[MENU_LINE_LEN];

	print_header((CHAR8 *)"Zendroid 16 Installer", (CHAR8 *)"Select an NVMe Disk");

	for (i = 0; i < nb; i++) {
		format_size(disks[i].capacity_bytes, size, sizeof(size));

		set_attr(ATTR_OK);
		print_line((CHAR8 *)" [%ld]  NVMe   %a   %a   S/N ...%a",
			   (INT64)(i + 1),
			   disks[i].model[0] ? disks[i].model :
			   (CHAR8 *)"(unknown model)",
			   size,
			   disks[i].serial[0] ? disks[i].serial :
			   (CHAR8 *)"????");
	}

	set_attr(ATTR_NORMAL);
	print_line((CHAR8 *)"");

	set_attr(ATTR_HINT);
	print_line((CHAR8 *)" [R] Rescan Disks                    [ESC] Return to Main Menu");
	print_line((CHAR8 *)" Select an option: ");
	set_attr(ATTR_NORMAL);
}

struct main_row {
	BOOLEAN is_region;
	UINTN index;
};

static UINTN build_rows(const struct installer_plan *plan,
			struct main_row *rows, UINTN max)
{
	UINTN i, nb = 0;

	for (i = 0; plan->disk.entries && i < plan->disk.nb_entries && nb < max; i++) {
		if (!CompareGuid(&plan->disk.entries[i].type, &NullGuid))
			continue;

		rows[nb].is_region = FALSE;
		rows[nb].index = i;
		nb++;
	}

	for (i = 0; i < plan->region_nb && nb < max; i++) {
		rows[nb].is_region = TRUE;
		rows[nb].index = i;
		nb++;
	}

	return nb;
}

UINTN installer_menu_show_main(const struct installer_plan *plan, UINTN page)
{
	struct main_row rows[GPT_ENTRIES + INSTALLER_MAX_REGIONS];
	UINTN nb_rows, i, first, last, pages;
	CHAR8 size[MENU_LINE_LEN];

	print_header((CHAR8 *)"Zendroid 16 Installer", NULL);

	print_disk_identity(&plan->disk);

	print_line((CHAR8 *)"------------------------------------------------------------");
	print_line((CHAR8 *)" ID    Partition                    Size          Status");
	print_line((CHAR8 *)"------------------------------------------------------------");

	nb_rows = build_rows(plan, rows, ARRAY_SIZE(rows));
	pages = (nb_rows + INSTALLER_MENU_PAGE_ROWS - 1) / INSTALLER_MENU_PAGE_ROWS;
	if (!pages)
		pages = 1;

	if (page >= pages)
		page = pages - 1;

	first = page * INSTALLER_MENU_PAGE_ROWS;
	last = first + INSTALLER_MENU_PAGE_ROWS;
	if (last > nb_rows)
		last = nb_rows;

	for (i = first; i < last; i++) {
		if (rows[i].is_region) {
			const struct installer_region *region =
				&plan->regions[rows[i].index];

			format_size(region->bytes, size, sizeof(size));

			set_attr(region->eligible ? ATTR_OK : ATTR_DIM);
			print_line((CHAR8 *)" [%ld]   Unallocated              %a       %a",
				   (INT64)(rows[i].index + 1), size,
				   region->eligible ? (CHAR8 *)"Available" :
				   (CHAR8 *)"Too small");
			set_attr(ATTR_NORMAL);
			continue;
		}

		{
			struct gpt_partition *part =
				&plan->disk.entries[rows[i].index];
			UINT64 bytes = (part->ending_lba + 1 - part->starting_lba) *
				(UINT64)plan->disk.block_size;

			format_size(bytes, size, sizeof(size));

			set_attr(ATTR_NORMAL);
			print_line((CHAR8 *)" P%-4ld %s [%a]   %a   Existing",
				   (INT64)(rows[i].index + 1),
				   part->name[0] ? part->name : L"(Unnamed)",
				   partition_type_name(&part->type), size);
		}
	}

	print_line((CHAR8 *)"------------------------------------------------------------");

	if (!plan->disk.gpt_loaded) {
		set_attr(ATTR_DANGER);
		print_line((CHAR8 *)" No usable GPT on this disk: only a whole-disk install is possible.");
		set_attr(ATTR_NORMAL);
	}

	if (!installer_plan_disk_big_enough(plan)) {
		set_attr(ATTR_DANGER);
		print_line((CHAR8 *)" This disk is smaller than 64 GiB: installation is disabled.");
		set_attr(ATTR_NORMAL);
	} else if (!installer_plan_has_eligible_region(plan)) {
		set_attr(ATTR_DANGER);
		print_line((CHAR8 *)" No free region larger than 64 GiB.");
		set_attr(ATTR_NORMAL);
	}

	for (i = 0; i < plan->region_nb; i++) {
		if (!plan->regions[i].eligible)
			continue;

		format_size(plan->regions[i].bytes, size, sizeof(size));
		set_attr(ATTR_OK);
		print_line((CHAR8 *)" [%ld] Install Zendroid into %a",
			   (INT64)(i + 1), size);
	}

	if (installer_plan_disk_big_enough(plan)) {
		set_attr(ATTR_DANGER);
		print_line((CHAR8 *)" [0] ERASE ENTIRE DISK AND INSTALL");
		set_attr(ATTR_NORMAL);
	}

	set_attr(ATTR_HINT);
	print_line((CHAR8 *)"");
	print_line((CHAR8 *)" [D] Select Another Disk       [R] Refresh Disk Information");
	print_line((CHAR8 *)" [ESC] Exit and Reboot         Page %ld/%ld",
		   (INT64)(page + 1), (INT64)pages);
	print_line((CHAR8 *)" Select an option: ");
	set_attr(ATTR_NORMAL);

	return pages;
}

void installer_menu_show_region_confirm(const struct installer_plan *plan)
{
	CHAR8 size[MENU_LINE_LEN];

	print_header((CHAR8 *)"Zendroid 16 Installer",
		     (CHAR8 *)"Confirm Installation");

	print_disk_identity(&plan->disk);

	format_size(plan->new_region_bytes, size, sizeof(size));

	print_line((CHAR8 *)" Selected Region : #%ld", (INT64)(plan->selected_region + 1));
	print_line((CHAR8 *)" Region Size     : %a", size);
	print_line((CHAR8 *)" Start LBA       : %ld",
		   (INT64)plan->new_region_start_lba);
	print_line((CHAR8 *)" End LBA         : %ld (exclusive)",
		   (INT64)plan->new_region_end_lba);
	print_line((CHAR8 *)" New Partitions  : %ld", (INT64)plan->new_part_nb);
	print_line((CHAR8 *)" Fixed Size      : %ld MiB",
		   (INT64)plan->template_fixed_mib);
	print_line((CHAR8 *)" Userdata        : %ld MiB", (INT64)plan->userdata_mib);
	print_line((CHAR8 *)"");
	print_line((CHAR8 *)" Existing partitions will be preserved.");

	set_attr(ATTR_HINT);
	print_line((CHAR8 *)"");
	print_line((CHAR8 *)" [Y] Confirm Installation      [N / ESC] Return to Main Menu");
	print_line((CHAR8 *)" Select an option: ");
	set_attr(ATTR_NORMAL);
}

void installer_menu_show_erase_confirm_1(const struct installer_plan *plan)
{
	print_header((CHAR8 *)"Zendroid 16 Installer",
		     (CHAR8 *)"WARNING! DATA LOSS!   (1/2)");

	set_attr(ATTR_DANGER);
	print_disk_identity(&plan->disk);
	print_line((CHAR8 *)" Partitions   : %ld",
		   (INT64)used_entry_count(&plan->disk));
	print_line((CHAR8 *)"");
	print_line((CHAR8 *)" THIS OPERATION WILL ERASE ALL DATA ON THE SELECTED DISK!");
	print_line((CHAR8 *)" ALL OPERATING SYSTEMS, PARTITIONS AND FILES WILL BE LOST!");
	print_line((CHAR8 *)" THIS OPERATION CANNOT BE UNDONE!");

	set_attr(ATTR_HINT);
	print_line((CHAR8 *)"");
	print_line((CHAR8 *)" [Y] Continue                  [N / ESC] Return to Main Menu");
	print_line((CHAR8 *)" Select an option: ");
	set_attr(ATTR_NORMAL);
}

void installer_menu_show_erase_confirm_2(const struct installer_plan *plan)
{
	print_header((CHAR8 *)"Zendroid 16 Installer",
		     (CHAR8 *)"FINAL WARNING!   (2/2)");

	set_attr(ATTR_DANGER);
	print_disk_identity(&plan->disk);
	print_line((CHAR8 *)"");
	print_line((CHAR8 *)" ALL DATA ON THIS DISK WILL BE ERASED!");
	print_line((CHAR8 *)" THIS IS YOUR LAST CHANCE TO CANCEL.");
	print_line((CHAR8 *)"");
	print_line((CHAR8 *)" Type ERASE in uppercase and press ENTER to confirm.");
	print_line((CHAR8 *)" > ");

	set_attr(ATTR_HINT);
	print_line((CHAR8 *)"");
	print_line((CHAR8 *)" [ESC] Return to Main Menu");
	set_attr(ATTR_NORMAL);
}

void installer_menu_show_error(const CHAR8 *title, const CHAR8 *detail,
			       const CHAR8 *hint)
{
	print_header((CHAR8 *)"Zendroid 16 Installer", (CHAR8 *)"Installation Stopped");

	set_attr(ATTR_DANGER);
	print_line((CHAR8 *)" [FAIL] %a", title ? title : (CHAR8 *)"Error");
	print_line((CHAR8 *)"");
	if (detail)
		print_line((CHAR8 *)" %a", detail);

	set_attr(ATTR_NORMAL);
	print_line((CHAR8 *)"");

	set_attr(ATTR_HINT);
	print_line((CHAR8 *)" %a", hint ? hint :
		   (CHAR8 *)"Press Any Key to Continue");
	set_attr(ATTR_NORMAL);
}

void installer_menu_show_done(const struct installer_plan *plan)
{
	print_header((CHAR8 *)"Zendroid 16 Installer",
		     (CHAR8 *)"Installation Complete");

	print_disk_identity(&plan->disk);
	print_line((CHAR8 *)" Mode          : %s", installer_plan_mode_string(plan));
	print_line((CHAR8 *)"");

	set_attr(ATTR_OK);
	print_line((CHAR8 *)" Zendroid has been installed.");
	set_attr(ATTR_NORMAL);

	set_attr(ATTR_HINT);
	print_line((CHAR8 *)"");
	print_line((CHAR8 *)" Press Any Key to Continue");
	set_attr(ATTR_NORMAL);
}
