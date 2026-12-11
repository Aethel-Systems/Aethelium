; Copyright (C) 2024-2026 Aethel-Systems. All rights reserved.
;
; This program is free software: you can redistribute it and/or modify
; it under the terms of the GNU General Public License as published by
; the Free Software Foundation, either version 3 of the License, or
; (at your option) any later version.
;
; This program is distributed in the hope that it will be useful,
; but WITHOUT ANY WARRANTY; without even the implied warranty of
; MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
; GNU General Public License for more details.
;
; You should have received a copy of the GNU General Public License
; along with this program. If not, see <https://www.gnu.org/licenses/>.
;
; =============================================================================
; aethel_layout.inc -- GENERATED FILE, DO NOT EDIT.
;
; Source of truth: core/toolsC/compiler/src/formats/{aetb,aki,hda}_layout.h
; Regenerate:      tools/gen_layout_inc.py --root <repo> --write
; Freshness gate:  tools/gen_layout_inc.py --root <repo> --check
;
; Every `%define` below is one header offset of one binary format.  The assembly
; weaver references these names instead of spelling out a hexadecimal offset, so
; an offset can only ever change in the C authority header.
; =============================================================================
; ---- from core/toolsC/compiler/src/formats/aetb_layout.h 
%define AETB_HDR_SIZE              0x100
%define AETB_OFF_CONSTANT_TRUTH    0x60
%define AETB_OFF_RELOC             0x70
%define AETB_OFF_IMPORT            0x80
%define AETB_OFF_IYA               0x90
%define AETB_OFF_SYMTAB            0xB0
%define AETB_OFF_STRTAB            0xC0
%define AETB_OFF_MODE              0xD0
%define AETB_OFF_CRC               0xD8
%define AETB_CRC_COVERAGE          0xD8
%define AETB_OFF_MAGIC             0x0
%define AETB_OFF_VERSION           0x4
%define AETB_OFF_APP_TYPE          0x8
%define AETB_OFF_FLAGS             0xC
%define AETB_OFF_LOGIC_ID          0x10
%define AETB_OFF_GENESIS           0x30
%define AETB_OFF_SIP_CONTEXT       0x38
%define AETB_OFF_ACT_FLOW          0x40
%define AETB_OFF_ACT_FLOW_SIZE     0x48
%define AETB_OFF_MIRROR_STATE      0x50
%define AETB_OFF_MIRROR_SIZE       0x58
%define AETB_OFF_CONSTANT_SIZE     0x68
%define AETB_OFF_RELOC_SIZE        0x78
%define AETB_OFF_IMPORT_SIZE       0x88
%define AETB_OFF_SYMTAB_SIZE       0xB8
%define AETB_OFF_STRTAB_SIZE       0xC8
%define AETB_OFF_TOTAL_CRC         0xDC
%define AETB_OFF_BUILD_TIMESTAMP   0xE0
%define AETB_OFF_BUILD_VERSION     0xE8
%define AETB_OFF_COMPILER_VERSION  0xEC
%define AETB_OFF_PULSE             0xF0
%define AETB_OFF_PULSE_SIZE        0xF8
%define AETB_PULSE_ALIGN           0x1000
%define AETB_SYMBOL_ENTRY_SIZE     0x20
%define AETB_RELOC_ENTRY_SIZE      0x10

; ---- from core/toolsC/compiler/src/formats/aki_layout.h 
%define AKI_HDR_SIZE               0x100
%define AKI_CRC_COVERAGE           0xD8
%define AKI_OFF_MAGIC              0x0
%define AKI_OFF_VERSION            0x4
%define AKI_OFF_FLAGS              0x8
%define AKI_OFF_TOTAL_SIZE         0xC
%define AKI_OFF_KERNEL_ID          0x10
%define AKI_OFF_GENESIS            0x30
%define AKI_OFF_ACT_FLOW           0x40
%define AKI_OFF_ACT_FLOW_SIZE      0x48
%define AKI_OFF_MIRROR_STATE       0x50
%define AKI_OFF_MIRROR_SIZE        0x58
%define AKI_OFF_CONSTANT_TRUTH     0x60
%define AKI_OFF_CONSTANT_SIZE      0x68
%define AKI_OFF_SIP_VECTOR         0x70
%define AKI_OFF_GENESIS_EXT        0x78
%define AKI_OFF_MODE_AFFINITY      0x80
%define AKI_OFF_AETHELA_FLAGS      0x81
%define AKI_OFF_NEXUS              0x90
%define AKI_OFF_VCORE_SCHEDULER    0xA0
%define AKI_OFF_AETHELA_ENGINE     0xA8
%define AKI_OFF_CRC                0xD8
%define AKI_OFF_PULSE_MEMORY       0xE8
%define AKI_OFF_PULSE              0xF0
%define AKI_OFF_PULSE_SIZE         0xF8
%define AKI_EXT_BASE               0x70

; ---- from core/toolsC/compiler/src/formats/hda_layout.h 
%define HDA_HDR_SIZE               0x100
%define HDA_CRC_COVERAGE           0xFC
%define HDA_OFF_MAGIC              0x0
%define HDA_OFF_VERSION            0x4
%define HDA_OFF_FLAGS              0x8
%define HDA_OFF_MACHINE_TYPE       0xC
%define HDA_OFF_BINDING_ID         0x10
%define HDA_OFF_CONTRACT_PT        0x30
%define HDA_OFF_BLUEPRINT          0x38
%define HDA_OFF_DEVICE_TYPE        0x38
%define HDA_OFF_HW_FINGERPRINT     0x40
%define HDA_OFF_SIP_REQUIREMENT    0x58
%define HDA_OFF_MODE_SUPPORT       0x5C
%define HDA_OFF_ACT_FLOW           0x60
%define HDA_OFF_ACT_FLOW_SIZE      0x68
%define HDA_OFF_MIRROR_STATE       0x70
%define HDA_OFF_MIRROR_SIZE        0x78
%define HDA_OFF_BRIDGE_ID          0x80
%define HDA_OFF_RESERVED           0xA0
%define HDA_OFF_CRC                0xFC
%define HDA_OFF_PULSE              0xF0
%define HDA_OFF_PULSE_SIZE         0xF8
%define HDA_MACHINE_TYPE_X86_64    0x3E
%define HDA_MACHINE_TYPE_ARM64     0xB7

; ---- from core/toolsC/compiler/src/formats/srv_layout.h 
%define SRV_HDR_SIZE               0x100
%define SRV_CRC_COVERAGE           0xFC
%define SRV_MAGIC                  0x21565253
%define SRV_VERSION                0x1
%define SRV_OFF_MAGIC              0x0
%define SRV_OFF_VERSION            0x4
%define SRV_OFF_FLAGS              0x8
%define SRV_OFF_MACHINE_TYPE       0xC
%define SRV_OFF_SPHERE_ID          0x10
%define SRV_OFF_GENESIS            0x30
%define SRV_OFF_SIP_POLICY         0x38
%define SRV_OFF_ACT_FLOW_OFF       0x40
%define SRV_OFF_ACT_FLOW_SIZE      0x48
%define SRV_OFF_MIRROR_OFF         0x50
%define SRV_OFF_MIRROR_SIZE        0x58
%define SRV_OFF_SCHEMA_OFF         0x60
%define SRV_OFF_SCHEMA_SIZE        0x68
%define SRV_OFF_PRIVILEGE          0x70
%define SRV_OFF_MODE               0x74
%define SRV_OFF_CRC                0xFC
%define SRV_OFF_PULSE              0xF0
%define SRV_OFF_PULSE_SIZE         0xF8
%define SRV_MACHINE_TYPE_X86_64    0x3E
%define SRV_MACHINE_TYPE_ARM64     0xB7

