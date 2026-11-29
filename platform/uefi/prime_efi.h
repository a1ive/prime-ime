/* SPDX-License-Identifier: MPL-2.0 */
/*
 * The one place where EDK2's MdePkg headers are included (plan.md §9.3:
 * headers only, no EDK2 build system or libraries). LVGL uses this file
 * through LV_USE_UEFI_INCLUDE.
 */
#ifndef PRIME_EFI_H
#define PRIME_EFI_H

/* Base.h defines NULL itself; avoid a redefinition warning. */
#undef NULL

#include <Uefi.h>
#include <Base.h>
#include <Protocol/SimplePointer.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/AbsolutePointer.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/SimpleTextIn.h>
#include <Protocol/SimpleTextInEx.h>
#include <Protocol/SimpleTextOut.h>
#include <Protocol/Timestamp.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/EdidActive.h>
#include <Protocol/DevicePath.h>
#include <Protocol/HiiDatabase.h>
#include <Guid/FileInfo.h>

#endif
