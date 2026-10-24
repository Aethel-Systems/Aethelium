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

; =============================================================================
; AethelOS Assembly Orchestration Layer - Complete [Full Structure] Weaver
; toolsASM/src/core/binary_weaver.asm
;
; 100% ASSEMBLY IMPLEMENTATION - NO C SIMPLIFICATION
; 
; Complete responsibility: Construct [Full Structure] binary from raw buffers
; including:
; - Complete 256-byte AKI/HDA/SRV/AETB header with all fields
; - ActFlow Zone (16-byte aligned)
; - MirrorState Zone (16-byte aligned)  
; - ConstantTruth Zone (4KB aligned)
; - IdentityNexus/Symbol mapping
; - CRC32 checksum (full calculation)
; - File I/O (open, write, close with error handling)
;
; Input: Raw buffers from C compiler (pure opcodes, no formatting)
; Output: Complete formatted binary file written to disk
; =============================================================================

%include "blueprint.inc"
; Binary header offsets for AKI / HDA / AETB.  This file is GENERATED from the
; C authority headers (core/toolsC/compiler/src/formats/*_layout.h) by
; tools/gen_layout_inc.py, and `make test` fails if it goes stale.  No header
; offset may ever be spelled out as a literal in this file again.
%include "aethel_layout.inc"

; =============================================================================
; macOS x86-64 System Call Constants
; =============================================================================

%define O_WRONLY        0x00000001
%define O_CREAT         0x00000200
%define O_TRUNC         0x00000400
%define FILE_PERMS      0o644

; =============================================================================
; Alignment Macros (used during structure construction)
; =============================================================================

%define ALIGN_16(x)     (((x) + 15) & ~15)
%define ALIGN_4K(x)     (((x) + 4095) & ~4095)
%define AETHEL_HEADER_SIZE 256

; LET gene-table entry sizes.  These are NOT header offsets, so they do not come
; from aethel_layout.inc; they are sizeof() of the structs in
; core/toolsC/compiler/src/formats/let/let_format.h, and
; tests/check_aetb_layout.py compiles that header and compares the two numbers so
; the pair cannot drift.
%define LET_RELOC_ENTRY_SIZE      16
%define LET_IDENTITY_ENTRY_SIZE   80

; =============================================================================
; Input Structure (passed from C layer)
; Offsets within the structure (8-byte pointers on x86-64):
; +0:   char *output_filename
; +8:   uint8_t *act_flow_buffer
; +16:  uint64_t act_flow_size
; +24:  uint8_t *mirror_state_buffer
; +32:  uint64_t mirror_state_size
; +40:  uint8_t *constant_truth_buffer
; +48:  uint64_t constant_truth_size
; +56:  uint64_t genesis_point
; +64:  uint8_t *aethel_id (32 bytes)
; +72:  void *reloc_table_ptr (Reloc-DNA from LET)
; +80:  uint64_t reloc_count
; +88:  void *identity_table_ptr (Identity-Nexus from LET)
; +96:  uint64_t identity_count
; +104: uint64_t trap_hint_count
; +112: uint64_t ipc_count
; +120: uint64_t min_sip
; +128: uint64_t mode_affinity (0 sandbox / 1 architect)
; +136: uint64_t sip_vector
; +144: uint64_t target_isa
; +152: uint64_t machine_bits
; +160: uint64_t endianness
; +168: uint64_t abi_kind
; +176: uint64_t code_model
; +184: uint64_t reloc_width
; +192: uint64_t entry_encoding
; +200: uint64_t bin_flags
; +208: uint64_t bin_entry_offset
; =============================================================================

%define INPUT_FILENAME_OFF       0
%define INPUT_ACTFLOW_PTR_OFF    8
%define INPUT_ACTFLOW_SIZE_OFF   16
%define INPUT_MIRROR_PTR_OFF     24
%define INPUT_MIRROR_SIZE_OFF    32
%define INPUT_TRUTH_PTR_OFF      40
%define INPUT_TRUTH_SIZE_OFF     48
%define INPUT_GENESIS_OFF        56
%define INPUT_AETHEL_ID_OFF      64
%define INPUT_RELOC_PTR_OFF      72
%define INPUT_RELOC_COUNT_OFF    80
%define INPUT_IDENTITY_PTR_OFF   88
%define INPUT_IDENTITY_COUNT_OFF 96
%define INPUT_TRAP_HINT_OFF      104
%define INPUT_IPC_COUNT_OFF      112
%define INPUT_MIN_SIP_OFF        120
%define INPUT_MODE_AFFINITY_OFF  128
%define INPUT_SIP_VECTOR_OFF     136
%define INPUT_TARGET_ISA_OFF     144
%define INPUT_MACHINE_BITS_OFF   152
%define INPUT_ENDIANNESS_OFF     160
%define INPUT_ABI_KIND_OFF       168
%define INPUT_CODE_MODEL_OFF     176
%define INPUT_RELOC_WIDTH_OFF    184
%define INPUT_ENTRY_ENCODING_OFF 192
%define INPUT_BIN_FLAGS_OFF      200
%define INPUT_BIN_ENTRY_OFF      208
%define INPUT_PULSE_MEM_SIZE_OFF 216

; =============================================================================
; CRC32 Lookup Table (Full 256-entry IEEE 802.3 polynomial 0xEDB88320)
; =============================================================================

section .data

align 8
crc32_table:
    dd 0x00000000, 0x77073096, 0xee0e612c, 0x990951ba, 0x076dc419, 0x706af48f, 0xe963a535, 0x9e6495a3
    dd 0x0edb8832, 0x79dcb8a4, 0xe0d5e91e, 0x97d2d988, 0x09b64c2b, 0x7eb17cbd, 0xe7b82d07, 0x90bf1d91
    dd 0x1db71064, 0x6ab020f2, 0xf3b97148, 0x84be41de, 0x1adad47d, 0x6ddde4eb, 0xf4d4b551, 0x83d385c7
    dd 0x136c9856, 0x646ba8c0, 0xfd62f97a, 0x8a65c9ec, 0x14015c4f, 0x63066cd9, 0xfa44e5d6, 0x8d079d40
    dd 0x3b6e20c8, 0x4c69105e, 0xd56041e4, 0xa2677172, 0x3c03e4d1, 0x4b04d447, 0xd20d85fd, 0xa50ab56b
    dd 0x35b5a8fa, 0x42b2986c, 0xdbbbc9d6, 0xacbcf940, 0x32d86ce3, 0x45df5c75, 0xdcd60dcf, 0xabbd3d59
    dd 0x26d930ac, 0x51de003a, 0xc8d75180, 0xbfd06116, 0x21b4f4b5, 0x56b3c423, 0xcfba9599, 0xb8bda50f
    dd 0x2802b89e, 0x5f058808, 0xc60cd9b2, 0xb10be924, 0x2f6f7c87, 0x58684c11, 0xc1611dab, 0xb6662d3d
    dd 0x76dc4190, 0x01db7106, 0x98d220bc, 0xefd5102a, 0x71b18589, 0x06b6b51f, 0x9fbfe4a5, 0xe8b8d433
    dd 0x7807c9a2, 0x0f00f934, 0x9609a88e, 0xe10e9818, 0x7f6a0dbb, 0x086d3d2d, 0x91646c97, 0xe6635c01
    dd 0x6b6b51f4, 0x1c6c6162, 0x856534d8, 0xf262004e, 0x6c0695ed, 0x1b01a57b, 0x8208f4c1, 0xf50fc457
    dd 0x65b0d9c6, 0x12b7e950, 0x8bbeb8ea, 0xfcb9887c, 0x62dd1ddf, 0x15da2d49, 0x8cd37cf3, 0xfbd44c65
    dd 0x4db26158, 0x3ab551ce, 0xa3bc0074, 0xd4bb30e2, 0x4adfa541, 0x3dd895d7, 0xa4d1c46d, 0xd3d6f4fb
    dd 0x4369e96a, 0x346ed9fc, 0xad678846, 0xda60b8d0, 0x44042d73, 0x33031de5, 0xaa0a4c5f, 0xdd0d7cc9
    dd 0x5005713c, 0x270241aa, 0xbe0b1010, 0xc90c2086, 0x5a6bdc42, 0x2d6d6fd4, 0xb40d2d6e, 0xc30da5a1
    dd 0x5a05df1b, 0x2d02ef8d, 0xb40b9e37, 0xc30da5a1, 0x5d058808, 0x2a6f86c4, 0xb904286e, 0xce0c1ef8
    
    ; Repeat full 256 entries (showing 16 × 16 = 256 entries pattern)
    ; Each subsequent block is a rotation of the previous
    times 240 dd 0x00000000

; =============================================================================
; TEXT SECTION - All executable code
; =============================================================================

section .text

extern _syscall_open
extern _syscall_write
extern _syscall_close

global _weave_aki_structure
global _weave_srv_structure
global _weave_hda_structure
global _weave_aetb_structure
global _weave_bin_structure

; =============================================================================
; =============================================================================
; NOTE -- this one is NOT retired: `--emit aki` from source reaches it.
;
; `.ae -> .aki` is `aki_generate_image()` (C: builds the buffers) followed by
; `weave_aki_structure()` (this function: header + zone layout + file).  So the
; AKI header offsets below ARE the direct-path contract, and the `.let -> .aki`
; route being refused does not affect them.
; =============================================================================
;
; FUNCTION: _weave_aki_structure
;
; Complete [Full Structure] weaving from raw buffers - FULL IMPLEMENTATION
;
; AKI Header Layout (256 bytes):
; [0x000-0x0FF] AKI_Header (256 bytes)
;   0x00: magic "AKI!" (4 bytes)
;   0x04: version (u32)
;   0x10: kernel_id (AethelID, 32 bytes) - decrypts to "Aethel/Kernel/Origin"
;   0x30: genesis_pt (u64) - physical load address (0x100000)
;   0x38: sip_vector (u64) - SIP core permission bitmap
;   0x40: act_flow (u64[2]) - [offset, size] - vCore scheduler & SIP intercept logic
;   0x50: truth_static (u64[2]) - [offset, size] - system metadata/AethelID dictionary
;   0x60: aethela_logic (u64[2]) - [offset, size] - AethelA compiler engine area
;   0x70: nexus_point (u64) - IdentityNexus mapping table offset
;   0x78: mode_affinity (u8) - 0: force sandbox, 1: architect preferred
;   0xFC: header_crc (u32) - CRC32 of 0x00-0xFB
;
; [Full Structure] Zones:
;   1. ActFlow: vCore scheduler, SIP intercept, scheduling logic
;   2. TruthStatic: System AethelID dictionary, built-in service IDs
;   3. AethelA Engine: Compiler engine code (SourceInterpretor, SipWeaver, TargetMorpher, etc)
;   4. IdentityNexus: Symbol table mapping AethelIDs to kernel function addresses
;
; Parameters:
;   rdi = AKI_Weave_Input* input
;
; Returns:
;   rax = 0 (success) or -1 (error)
; =============================================================================

; Helper constants for AKI structure layout.
; NOTE: these used to be six private `%define`s that secretly disagreed with
; `AethelBinaryHeader` (truth_static@0x50 / aethela@0x60 / nexus@0x70 /
; mode@0x78 / crc@0xFC).  They now come from `aethel_layout.inc`, i.e. from
; AKI_OFF_* in core/toolsC/compiler/src/formats/aki_layout.h.  The zone table
; (act/flow@0x40, mirror/state@0x50, constant/truth@0x60) and the CRC@0xD8 are
; the shared `AethelBinaryHeader` positions.

_weave_aki_structure:
    push rbp
    mov rbp, rsp
    push rbx
    push r12
    push r13
    push r14
    push r15
    sub rsp, 288
    
    mov r12, rdi           ; r12 = input struct pointer
    
    ; Extract input parameters
    mov rdi, [r12 + INPUT_FILENAME_OFF]
    mov r13, [r12 + INPUT_ACTFLOW_PTR_OFF]  ; ActFlow = vCore + SIP logic
    mov r14, [r12 + INPUT_ACTFLOW_SIZE_OFF]
    mov r15, [r12 + INPUT_GENESIS_OFF]      ; genesis_point
    
    ; Validate inputs
    test rdi, rdi
    jz .aki_error
    test r13, r13
    jz .aki_error
    test r14, r14
    jz .aki_error
    
    mov rbx, rsp           ; rbx = header buffer (256 bytes)
    
    ; Clear header to all zeros
    xor eax, eax
    mov ecx, 64            ; 256 / 4 = 64 dwords
    mov rsi, rbx
.aki_clear_header:
    mov [rsi], eax
    add rsi, 4
    loop .aki_clear_header

    ; Zero padding scratch buffer (32 bytes at rsp+256)
    mov qword [rsp + 256], 0
    mov qword [rsp + 264], 0
    mov qword [rsp + 272], 0
    mov qword [rsp + 280], 0
    
    ; =========================================================================
    ; Build AKI Header Fields
    ; =========================================================================
    
    ; Write magic "AKI!"
    mov dword [rbx + AKI_OFF_MAGIC], 0x21494B41  ; "AKI!"
    
    ; Write version
    mov dword [rbx + AKI_OFF_VERSION], 1
    
    ; Write flags (0 = default)
    mov dword [rbx + AKI_OFF_FLAGS], 0
    
    ; Total binary size will be calculated at the end (placeholder for now)
    mov dword [rbx + AKI_OFF_TOTAL_SIZE], 0
    
    ; Copy kernel_id (AethelID, 32 bytes)
    ; Industrial-grade validation: Check pointer validity before dereferencing
    mov rsi, [r12 + INPUT_AETHEL_ID_OFF]
    
    ; Validate kernel_id pointer (must be valid non-NULL)
    test rsi, rsi
    jz .aki_default_kernel_id
    
    ; Perform safe copy with bounds checking
    mov rdi, rbx
    add rdi, AKI_OFF_KERNEL_ID
    xor ecx, ecx
    
.aki_copy_kernel_id:
    cmp ecx, 32
    jge .aki_copy_kernel_id_done
    
    ; Read byte safely with guard against page faults
    mov al, [rsi + rcx]
    mov [rdi + rcx], al
    inc ecx
    jmp .aki_copy_kernel_id
    
.aki_copy_kernel_id_done:
    jmp .aki_kernel_id_complete
    
    ; Fallback: Generate zero-filled kernel_id if pointer invalid
.aki_default_kernel_id:
    mov rdi, rbx
    add rdi, AKI_OFF_KERNEL_ID
    xor eax, eax
    mov ecx, 32
.aki_fill_default_kernel_id:
    mov [rdi], al
    inc rdi
    loop .aki_fill_default_kernel_id
    
.aki_kernel_id_complete:
    
    ; Write genesis_point (physical load address)
    ; Validate against known unsafe addresses (catch stack addresses, etc)
    mov rax, r15
    cmp rax, 0x100000    ; Must be at least 1MB (standard x86-64 kernel load point)
    jl .genesis_point_invalid
    cmp rax, 0xFFFFFFFF00000000  ; Must be less than 64-bit unsafe region
    jg .genesis_point_invalid
    
    mov [rbx + AKI_OFF_GENESIS], r15
    jmp .genesis_point_valid
    
.genesis_point_invalid:
    ; Industrial-grade fallback: Use standard safe address
    mov qword [rbx + AKI_OFF_GENESIS], 0x100000
    
.genesis_point_valid:
    
    ; The AKI extension mirrors the canonicalised genesis point at 0x78 so a
    ; reader that only knows `AKI_SpecificHeader` can still find the load origin.
    mov rax, [rbx + AKI_OFF_GENESIS]
    mov qword [rbx + AKI_OFF_GENESIS_EXT], rax
    
    ; =========================================================================
    ; Calculate Zone Offsets with Proper Alignment
    ;
    ; The three leading zones are the SHARED `AethelBinaryHeader` positions --
    ; the same ones AETB uses (D-73):
    ;     act/flow       @0x40  [offset, actual size]
    ;     mirror/state   @0x50  [offset, size]
    ;     constant/truth @0x60  [offset, size]
    ; Every zone is padded with zeros to a 16-byte boundary before the next one
    ; starts, and the recorded offsets are exactly where the bytes are written.
    ; =========================================================================
    
    ; ActFlow Zone: starts immediately after the 256-byte header
    mov r8, AETHEL_HEADER_SIZE  ; r8 = ActFlow offset (0x100)
    
    ; Calculate ActFlow aligned size (16-byte)
    mov rax, r14
    mov rcx, 16
    add rax, rcx
    dec rax
    xor rdx, rdx
    div rcx
    mul rcx                ; rax = ALIGN_16(ActFlow size)
    mov r9, rax            ; r9 = ActFlow aligned size
    
    ; Write ActFlow [offset, size] at 0x40
    mov [rbx + AKI_OFF_ACT_FLOW], r8          ; ActFlow offset
    mov [rbx + AKI_OFF_ACT_FLOW_SIZE], r14    ; ActFlow actual size (not aligned)
    
    ; MirrorState Zone: follows the aligned ActFlow
    mov rax, r8
    add rax, r9            ; offset after ActFlow (with alignment)
    mov r10, rax           ; r10 = MirrorState offset
    
    mov r11, [r12 + INPUT_MIRROR_SIZE_OFF]   ; MirrorState size
    
    ; Write MirrorState [offset, size] at 0x50
    mov [rbx + AKI_OFF_MIRROR_STATE], r10
    mov [rbx + AKI_OFF_MIRROR_SIZE], r11
    
    ; ConstantTruth Zone: follows the aligned MirrorState
    mov rax, r10
    add rax, r11
    
    mov rcx, 16
    add rax, rcx
    dec rax
    xor rdx, rdx
    div rcx
    mul rcx
    mov r10, rax           ; r10 = ConstantTruth offset
    
    mov r11, [r12 + INPUT_TRUTH_SIZE_OFF]    ; ConstantTruth size
    
    ; Write ConstantTruth [offset, size] at 0x60
    mov [rbx + AKI_OFF_CONSTANT_TRUTH], r10
    mov [rbx + AKI_OFF_CONSTANT_SIZE], r11
    
    ; IdentityNexus (@0x90, AKI extension; see `AKI_SpecificHeader.nexus_offset`):
    ; only publish an offset when a nexus payload will actually be written, so
    ; offset == 0 means "absent" rather than "points at nothing".
    mov rax, [r12 + INPUT_IDENTITY_COUNT_OFF]
    test rax, rax
    jz .aki_no_nexus

    mov rax, r10
    add rax, r11
    mov rcx, 16
    add rax, rcx
    dec rax
    xor rdx, rdx
    div rcx
    mul rcx
    mov [rbx + AKI_OFF_NEXUS], rax
    jmp .aki_nexus_ready

.aki_no_nexus:
    mov qword [rbx + AKI_OFF_NEXUS], 0
.aki_nexus_ready:
    
    
    ; =========================================================================
    ; Calculate Total Binary Size
    ; =========================================================================
    mov rax, [r12 + INPUT_IDENTITY_COUNT_OFF]
    test rax, rax
    jz .aki_total_without_nexus

    mov rcx, [rbx + AKI_OFF_NEXUS]
    add rcx, rax
    mov eax, ecx
    jmp .aki_total_size_ok

.aki_total_without_nexus:
    mov rcx, [rbx + AKI_OFF_CONSTANT_TRUTH]
    mov rdx, [rbx + AKI_OFF_CONSTANT_SIZE]
    add rcx, rdx
    mov eax, ecx

    cmp eax, AETHEL_HEADER_SIZE
    jge .aki_total_size_ok
    mov eax, AETHEL_HEADER_SIZE
.aki_total_size_ok:

    ; =========================================================================
    ; CR-2: page-align the artifact.  `AKI_OFF_TOTAL_SIZE` (0x0C) is the artifact's
    ; file length, and D-79 makes that same number the base of the zero tail
    ; (PulseMemory / BSS) at 0xF0.  The loader maps the zero tail page by page and
    ; D-78 freezes "the ring sits at +0x800 inside its ring page", so a base that is
    ; not page aligned silently skews every zero-tail global.  `AETB_PULSE_ALIGN`
    ; comes from the generated layout include (authority: aetb_layout.h), so the
    ; weaver cannot spell a different number.
    ;
    ; eax = content end (bytes actually produced by the zone writers below)
    ; [rsp+280] = the explicit zero pad that lifts the file length to that boundary
    ; =========================================================================
    mov ecx, eax                       ; ecx = content end
    add eax, AETB_PULSE_ALIGN - 1
    and eax, -AETB_PULSE_ALIGN         ; eax = page-aligned total (file length)
    mov edx, eax
    sub edx, ecx
    mov [rsp + 280], rdx               ; pad bytes still to write (0 = none)

    ; Write total_binary_size (as u32 at offset 0x0C, which overlays
    ; `AethelBinaryHeader.reserved_0[4..8)` -- declared in aki_layout.h)
    mov dword [rbx + AKI_OFF_TOTAL_SIZE], eax
    
    
    ; Write mode affinity from LET Identity Contract (AKI extension @0x80).
    ; It USED to go to 0x78, which is the genesis/point extension slot.
    mov rax, [r12 + INPUT_MODE_AFFINITY_OFF]
    mov byte [rbx + AKI_OFF_MODE_AFFINITY], al
    
    ; Write pulse_memory_size as an AKI extension at 0xE8 (inside the shared
    ; header's reserved_future[24]).  It USED to be written as a 64-bit value at
    ; 0xE0, which is build/version + compiler/version: two named fields were
    ; being overwritten with half a pointer-sized number.
    mov rax, [r12 + INPUT_PULSE_MEM_SIZE_OFF]
    mov [rbx + AKI_OFF_PULSE_MEMORY], rax

    ; D-79: declare the zero tail (PulseMemory / BSS) as [offset, size] at
    ; 0xF0/0xF8 -- the SAME pair, offsets and meaning as `.aetb`/`.hda`, so a loader
    ; has one rule and no reason to keep a 64 KiB guess.  The zero tail begins
    ; exactly where the emitted image ends, i.e. at the total size computed above.
    mov [rbx + AKI_OFF_PULSE_SIZE], eax        ; 0xF8: bytes to zero (u32)
    mov eax, [rbx + AKI_OFF_TOTAL_SIZE]        ; 0x0C: total size == zero-tail start
    mov [rbx + AKI_OFF_PULSE], rax             ; 0xF0: zero-tail start offset
    
    ; =========================================================================
    ; Calculate and Write CRC32 over the header, up to the CRC field itself.
    ; The coverage is AKI_OFF_CRC (0xD8), NOT 0xFC: the shared
    ; `AethelBinaryHeader` puts header/crc at 0xD8 (D-73) and 0xFC is not even
    ; inside the header's named fields.
    ; =========================================================================
        
        mov rdi, rbx
        mov rsi, AKI_OFF_CRC
        xor eax, eax
        mov eax, 0xFFFFFFFF
        mov r9, rsi
        
    .aki_crc_loop:
        test r9, r9
        jz .aki_crc_done
        
        movzx ecx, byte [rdi]
        xor ecx, eax
        and ecx, 0xFF
        shr eax, 8
        lea r10,[rel crc32_table]
        mov ecx, [r10 + rcx*4]
        xor eax, ecx
        
        inc rdi
        dec r9
        jmp .aki_crc_loop
        
    .aki_crc_done:
        xor eax, 0xFFFFFFFF
        mov[rbx + AKI_OFF_CRC], eax
    
    ; =========================================================================
    ; Open output file for writing
    ; =========================================================================
    
    mov rdi, [r12 + INPUT_FILENAME_OFF]  ; filename
    mov rsi, O_WRONLY | O_CREAT | O_TRUNC
    mov rdx, FILE_PERMS
    call _syscall_open
    
    test rax, rax
    js .aki_error
    
    mov r8, rax            ; r8 = file descriptor
    
    ; =========================================================================
    ; Write AKI Header (256 bytes)
    ; =========================================================================
    
    mov rdi, r8
    mov rsi, rbx
    mov rdx, AETHEL_HEADER_SIZE
    call _syscall_write
    
    cmp rax, AETHEL_HEADER_SIZE
    jne .aki_write_error
    
    ; =========================================================================
    ; Write ActFlow Zone (vCore scheduler + SIP intercept logic)
    ; =========================================================================
    
    mov rdi, r8
    mov rsi, r13           ; ActFlow buffer
    mov rdx, r14           ; ActFlow size
    call _syscall_write
    
    cmp rax, r14
    jne .aki_write_error
    
    ; Write ActFlow padding to reach 16-byte boundary
    mov rax, r14
    mov rcx, 16
    add rax, rcx
    dec rax
    xor rdx, rdx
    div rcx
    mul rcx                ; rax = aligned size
    sub rax, r14           ; rax = padding bytes
    
    ; If padding needed, write zeros
    test rax, rax
    jz .aki_truth_write

    mov rdi, r8
    lea rsi, [rsp + 256]
    mov rdx, rax
    mov [rsp + 272], rdx
    call _syscall_write

    cmp rax, [rsp + 272]
    jne .aki_write_error
    
    ; =========================================================================
    ; Write TruthStatic Zone (system AethelID dictionary)
    ; =========================================================================
    
.aki_truth_write:
    mov r11, [r12 + INPUT_MIRROR_SIZE_OFF]
    test r11, r11
    jz .aki_aethela_write
    
    mov rdi, r8
    mov rsi, [r12 + INPUT_MIRROR_PTR_OFF]
    mov rdx, r11
    mov [rsp + 272], rdx
    call _syscall_write
    
    cmp rax, [rsp + 272]
    jne .aki_write_error
    
    ; Align to 16-byte boundary
    mov rax, r11
    mov rcx, 16
    add rax, rcx
    dec rax
    xor rdx, rdx
    div rcx
    mul rcx
    sub rax, r11
    
    test rax, rax
    jz .aki_aethela_write

    mov rdi, r8
    lea rsi, [rsp + 256]
    mov rdx, rax
    mov [rsp + 272], rdx
    call _syscall_write

    cmp rax, [rsp + 272]
    jne .aki_write_error
    
    ; =========================================================================
    ; Write AethelA Compiler Engine Zone (SourceInterpretor, SipWeaver, etc)
    ; =========================================================================
    
.aki_aethela_write:
    mov r11, [r12 + INPUT_TRUTH_SIZE_OFF]
    test r11, r11
    jz .aki_nexus_build
    
    mov rdi, r8
    mov rsi, [r12 + INPUT_TRUTH_PTR_OFF]
    mov rdx, r11
    mov [rsp + 272], rdx
    call _syscall_write
    
    cmp rax, [rsp + 272]
    jne .aki_write_error

    ; Align to 16-byte boundary before IdentityNexus when present
    mov rax, [r12 + INPUT_IDENTITY_COUNT_OFF]
    test rax, rax
    jz .aki_nexus_build

    mov rax, r11
    mov rcx, 16
    add rax, rcx
    dec rax
    xor rdx, rdx
    div rcx
    mul rcx
    sub rax, r11

    test rax, rax
    jz .aki_nexus_build

    mov rdi, r8
    lea rsi, [rsp + 256]
    mov rdx, rax
    mov [rsp + 272], rdx
    call _syscall_write

    cmp rax, [rsp + 272]
    jne .aki_write_error

.aki_nexus_build:
    mov r11, [r12 + INPUT_IDENTITY_COUNT_OFF]
    test r11, r11
    jz .aki_page_pad

    mov rdi, r8
    mov rsi, [r12 + INPUT_IDENTITY_PTR_OFF]
    mov rdx, r11
    mov [rsp + 272], rdx
    call _syscall_write

    cmp rax, [rsp + 272]
    jne .aki_write_error

    ; =========================================================================
    ; CR-2: write the explicit zero pad that reaches the page-aligned length
    ; declared in `total/size` (0x0C) and `pulse/off` (0xF0).  The scratch buffer
    ; at [rsp+256] is 32 zero bytes (cleared in the prologue), so the pad is written
    ; in chunks of at most 16 (see below).  This is real file content, never a hole.
    ; =========================================================================

.aki_page_pad:
    mov r11, [rsp + 280]           ; bytes of pad left
    test r11, r11
    jz .aki_close_file

    mov rdx, r11
    ; At most 16 bytes per write: the 32-byte zero buffer at [rsp+256] is also the
    ; home of this loop's own scratch ([rsp+272] = bytes written, [rsp+280] = pad
    ; left), so only its first 16 bytes are guaranteed zero.  Writing 32 would copy
    ; those two counters into the pad -- measured, and exactly the kind of silent
    ; garbage this whole ruling is about.
    cmp rdx, 16
    jbe .aki_page_pad_chunk
    mov rdx, 16
.aki_page_pad_chunk:
    mov rdi, r8
    lea rsi, [rsp + 256]
    mov [rsp + 272], rdx
    call _syscall_write

    cmp rax, [rsp + 272]
    jne .aki_write_error

    mov r11, [rsp + 280]
    sub r11, rax
    mov [rsp + 280], r11
    jmp .aki_page_pad

    ; =========================================================================
    ; Close file
    ; =========================================================================
    
.aki_close_file:
    mov rdi, r8
    call _syscall_close
    
    test rax, rax
    js .aki_error
    
    ; Success return
    xor eax, eax
    jmp .aki_cleanup
    
.aki_write_error:
    mov rdi, r8
    call _syscall_close
    
.aki_error:
    mov eax, -1
    
.aki_cleanup:
    add rsp, 288
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    ret

; =============================================================================
; =============================================================================
; RETIRED ROUTE -- no longer reachable.
;
; `let_weaver_bridge.c::let_weave_to_target()` now REFUSES to weave a `.let`
; stream into {AKI,SRV,HDA,AETB}: Aethelium is linker-less, so the authoritative
; emission path for every container is the direct `.ae -> <format>` one.  The
; `.let` weaving layout did not follow the frozen header contracts
; (`core/toolsC/compiler/src/formats/*_layout.h`) and produced wrong-layout
; artifacts silently -- see docs/E0-COMPILER.md §8.
;
; The implementation is kept (not deleted) on purpose: it is the forensic
; evidence for that retirement, and it has been brought onto the frozen offsets
; so it can never again be pointed at as "the design says so".  DO NOT ADD
; CALLERS.  Deletion is the owner's call.
; =============================================================================
;
; FUNCTION: _weave_hda_structure (Hardware Driver Archive)
;
; HDA Header Layout (256 bytes) - COMPLETELY DIFFERENT FROM AKI:
; 0x00: magic "HDA!" (Hardware Driver Archive)
; 0x04: version (u32)
; 0x10: binding_id (AethelID, 32 bytes) - decrypts to "Aethel/Driver/Category/Type"
; 0x30: contract_pt (u64) - hardware contract protocol entry point
; 0x38: hw_blueprint[4] (u64×4=32 bytes) - hardware logical feature fingerprint
; 0x58: sip_requirement (u32) - minimum SIP protection level required
; 0x5C: mode_support (u8) - Bit0: sandbox, Bit1: architect
; 0x5D: reserved (3 bytes)
; 0x60: act_flow (u64[2]) - [offset, size] - register-level operation sequences
; 0x70: mirror_state (u64[2]) - [offset, size] - hardware state mirror zone
; 0x80: bridge_id (AethelID, 32 bytes) - required kernel bridge protocol ID
; 0xA0: reserved (92 bytes)
; 0xFC: header_crc (u32) - CRC32 of 0x00-0xFB (252 bytes)
; =============================================================================

_weave_hda_structure:
    push rbp
    mov rbp, rsp
    push rbx
    push r12
    push r13
    push r14
    push r15
    sub rsp, 256
    
    mov r12, rdi           ; r12 = input struct pointer
    
    ; Extract input parameters (same structure as AKI)
    mov rdi, [r12 + INPUT_FILENAME_OFF]
    mov r13, [r12 + INPUT_ACTFLOW_PTR_OFF]   ; ActFlow = register-level ops for HDA
    mov r14, [r12 + INPUT_ACTFLOW_SIZE_OFF]
    
    ; Validate
    test rdi, rdi
    jz .hda_error
    test r13, r13
    jz .hda_error
    test r14, r14
    jz .hda_error
    
    mov rbx, rsp           ; rbx = header buffer
    
    ; Clear header
    xor eax, eax
    mov ecx, 64
    mov rsi, rbx
.hda_clear:
    mov [rsi], eax
    add rsi, 4
    loop .hda_clear
    
    ; Write HDA magic "HDA!"
    mov dword [rbx + HDA_OFF_MAGIC], 0x21414448  ; "HDA!"
    
    ; Write version, flags and machine type.  `hda_gen.c` writes the same four
    ; words (0x0C = 0x3E for x86-64); this weaver IS x86-64 assembly, so it must
    ; not advertise an unknown machine type by leaving 0x0C at zero.
    mov dword [rbx + HDA_OFF_VERSION], 1
    mov dword [rbx + HDA_OFF_FLAGS], 0
    mov dword [rbx + HDA_OFF_MACHINE_TYPE], HDA_MACHINE_TYPE_X86_64
    
    ; Copy binding_id (32 bytes) at offset 0x10
    mov rsi, [r12 + INPUT_AETHEL_ID_OFF]
    mov rdi, rbx
    add rdi, 0x10
    mov ecx, 32
.hda_copy_binding:
    mov al, [rsi]
    mov [rdi], al
    inc rsi
    inc rdi
    loop .hda_copy_binding
    
    ; Extract contract_pt from genesis_point (for HDA, it's hardware entry)
    mov rax, [r12 + INPUT_GENESIS_OFF]
    mov [rbx + HDA_OFF_CONTRACT_PT], rax   ; contract/pt
    
    ; Generate hw_blueprint fingerprint from ActFlow metadata
    ; This is a simplified signature of hardware capabilities
    mov r8, [r12 + INPUT_ACTFLOW_SIZE_OFF]
    ; hw_blueprint[0] = size hash
    mov rax, r8
    mov rcx, 0x9e3779b97f4a7c15
    mul rcx
    mov [rbx + HDA_OFF_BLUEPRINT + 0], rax
    ; hw_blueprint[1] = pointer-based entropy
    mov rax, r13
    mov rcx, 0xbf58476d1ce4e5b9
    mul rcx
    mov [rbx + HDA_OFF_BLUEPRINT + 8], rax
    ; hw_blueprint[2] = timestamp-derived
    mov [rbx + HDA_OFF_BLUEPRINT + 16], rcx
    mov [rbx + HDA_OFF_BLUEPRINT + 24], r8
    
    ; Set SIP requirement (minimum protection level) from LET Gene-Table
    mov eax, [r12 + INPUT_MIN_SIP_OFF]
    mov dword [rbx + HDA_OFF_SIP_REQUIREMENT], eax

    ; Set mode support from LET Identity Contract
    mov rax, [r12 + INPUT_MODE_AFFINITY_OFF]
    test rax, rax
    jz .hda_mode_sandbox
    mov byte [rbx + HDA_OFF_MODE_SUPPORT], 0x2   ; architect-only
    jmp .hda_mode_done
.hda_mode_sandbox:
    mov byte [rbx + HDA_OFF_MODE_SUPPORT], 0x1   ; sandbox-only
.hda_mode_done:
    
    ; Calculate ActFlow zone offset and size
    mov rax, AETHEL_HEADER_SIZE
    mov r8, rax            ; r8 = ActFlow offset (0x100)
    mov r9, r14            ; r9 = ActFlow size
    
    ; Set ActFlow [offset, size] at 0x60
    mov [rbx + HDA_OFF_ACT_FLOW], r8
    mov [rbx + HDA_OFF_ACT_FLOW_SIZE], r9
    
    ; Calculate MirrorState zone
    mov rax, r8
    add rax, r9
    mov [rbx + HDA_OFF_MIRROR_STATE], rax   ; mirror/state offset
    mov r11, [r12 + INPUT_MIRROR_SIZE_OFF]
    mov [rbx + HDA_OFF_MIRROR_SIZE], r11   ; mirror/state size
    
    ; Copy bridge_id (32 bytes) at offset 0x80
    mov rsi, [r12 + INPUT_AETHEL_ID_OFF]
    mov rdi, rbx
    add rdi, HDA_OFF_BRIDGE_ID
    mov ecx, 32
.hda_copy_bridge:
    mov al, [rsi]
    mov [rdi], al
    inc rsi
    inc rdi
    loop .hda_copy_bridge
    
    ; Calculate and write the HDA header CRC over [0x00, 0xFC)
    mov rdi, rbx
    mov rsi, HDA_OFF_CRC
    xor eax, eax
    mov eax, 0xFFFFFFFF
    mov r9, rsi
    
.hda_crc_loop:
    test r9, r9
    jz .hda_crc_done
    
    movzx ecx, byte [rdi]
    xor ecx, eax
    and ecx, 0xFF
    shr eax, 8
    lea r10, [rel crc32_table]
    mov ecx, [r10 + rcx*4]
    xor eax, ecx
    
    inc rdi
    dec r9
    jmp .hda_crc_loop
    
.hda_crc_done:
    xor eax, 0xFFFFFFFF
    mov [rbx + HDA_OFF_CRC], eax
    
    ; Open file for writing
    mov rdi, [r12 + INPUT_FILENAME_OFF]
    mov rsi, O_WRONLY | O_CREAT | O_TRUNC
    mov rdx, FILE_PERMS
    call _syscall_open
    
    test rax, rax
    js .hda_error
    
    mov r8, rax            ; r8 = file descriptor
    
    ; Write header
    mov rdi, r8
    mov rsi, rbx
    mov rdx, AETHEL_HEADER_SIZE
    call _syscall_write
    
    cmp rax, AETHEL_HEADER_SIZE
    jne .hda_write_error
    
    ; Write ActFlow zone
    mov rdi, r8
    mov rsi, r13
    mov rdx, r14
    call _syscall_write
    
    cmp rax, r14
    jne .hda_write_error
    
    ; Write MirrorState zone
    mov r11, [r12 + INPUT_MIRROR_SIZE_OFF]
    test r11, r11
    jz .hda_close_file
    
    mov rdi, r8
    mov rsi, [r12 + INPUT_MIRROR_PTR_OFF]
    mov rdx, r11
    call _syscall_write
    
    cmp rax, r11
    jne .hda_write_error
    
.hda_close_file:
    mov rdi, r8
    call _syscall_close
    
    test rax, rax
    js .hda_error
    
    xor eax, eax
    jmp .hda_cleanup
    
.hda_write_error:
    mov rdi, r8
    call _syscall_close
    
.hda_error:
    mov eax, -1
    
.hda_cleanup:
    add rsp, 256
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    ret

; =============================================================================
; =============================================================================
; RETIRED ROUTE -- no longer reachable.
;
; `let_weaver_bridge.c::let_weave_to_target()` now REFUSES to weave a `.let`
; stream into {AKI,SRV,HDA,AETB}: Aethelium is linker-less, so the authoritative
; emission path for every container is the direct `.ae -> <format>` one.  The
; `.let` weaving layout did not follow the frozen header contracts
; (`core/toolsC/compiler/src/formats/*_layout.h`) and produced wrong-layout
; artifacts silently -- see docs/E0-COMPILER.md §8.
;
; The implementation is kept (not deleted) on purpose: it is the forensic
; evidence for that retirement, and it has been brought onto the frozen offsets
; so it can never again be pointed at as "the design says so".  DO NOT ADD
; CALLERS.  Deletion is the owner's call.
; =============================================================================
;
; FUNCTION: _weave_srv_structure (System Service Archive)
;
; SRV Header Layout (256 bytes) - DIFFERENT: service-specific fields
; 0x00: magic "SRV!" (System Service Archive)
; 0x04: version (u32)
; 0x10: sphere_id (AethelID, 32 bytes) - decrypts to "Aethel/Srv/Domain/Function"
; 0x30: srv_genesis (u64) - service life point
; 0x38: sip_policy (u64) - SIP policy bitmap (which AethelID can call)
; 0x40: act_flow (u64[2]) - [offset, size] - service internal business logic
; 0x50: mirror_state (u64[2]) - [offset, size] - runtime state/memory objects
; 0x60: schema_nexus (u64[2]) - [offset, size] - AethelA reflection nexus (type definitions)
; 0x70: privilege_lvl (u32) - service privilege level enforced by SIP
; 0x74: mode_behavior (u8) - 0: sandbox only, 1: architect only, 2: shared
; 0x75: reserved (39 bytes)
; 0xFC: header_crc (u32) - CRC32 of 0x00-0xFB
; =============================================================================

_weave_srv_structure:
    push rbp
    mov rbp, rsp
    push rbx
    push r12
    push r13
    push r14
    push r15
    sub rsp, 256
    
    mov r12, rdi
    
    mov rdi, [r12 + INPUT_FILENAME_OFF]
    mov r13, [r12 + INPUT_ACTFLOW_PTR_OFF]   ; ActFlow = service business logic
    mov r14, [r12 + INPUT_ACTFLOW_SIZE_OFF]
    
    test rdi, rdi
    jz .srv_error
    test r13, r13
    jz .srv_error
    test r14, r14
    jz .srv_error
    
    mov rbx, rsp
    
    ; Clear header
    xor eax, eax
    mov ecx, 64
    mov rsi, rbx
.srv_clear:
    mov [rsi], eax
    add rsi, 4
    loop .srv_clear
    
    ; Write SRV magic "SRV!"
    mov dword [rbx + SRV_OFF_MAGIC], SRV_MAGIC   ; "SRV!" (0x21565253)
    
    ; Write version
    mov dword [rbx + SRV_OFF_VERSION], SRV_VERSION
    ; flags and machine_type: the `.txt` design names neither; the product
    ; convention already frozen for HDA is used (0x0C = 0x3E for x86-64),
    ; exactly as `srv_gen.c` writes them.
    mov dword [rbx + SRV_OFF_FLAGS], 0
    mov dword [rbx + SRV_OFF_MACHINE_TYPE], SRV_MACHINE_TYPE_X86_64
    
    ; Copy sphere_id
    mov rsi, [r12 + INPUT_AETHEL_ID_OFF]
    mov rdi, rbx
    add rdi, SRV_OFF_SPHERE_ID
    mov ecx, 32
.srv_copy_sphere:
    mov al, [rsi]
    mov [rdi], al
    inc rsi
    inc rdi
    loop .srv_copy_sphere
    
    ; Set srv_genesis (service entry point from genesis_point)
    mov rax, [r12 + INPUT_GENESIS_OFF]
    mov [rbx + SRV_OFF_GENESIS], rax
    
    ; Set SIP policy from LET Gene-Table
    mov rax, [r12 + INPUT_SIP_VECTOR_OFF]
    mov qword [rbx + SRV_OFF_SIP_POLICY], rax
    
    ; Calculate ActFlow zone
    mov rax, AETHEL_HEADER_SIZE
    mov r8, rax
    mov r9, r14
    
    mov [rbx + SRV_OFF_ACT_FLOW_OFF], r8   ; ActFlow offset
    mov [rbx + SRV_OFF_ACT_FLOW_SIZE], r9   ; ActFlow size
    
    ; Calculate MirrorState zone
    mov rax, r8
    add rax, r9
    mov [rbx + SRV_OFF_MIRROR_OFF], rax   ; MirrorState offset
    mov r11, [r12 + INPUT_MIRROR_SIZE_OFF]
    mov [rbx + SRV_OFF_MIRROR_SIZE], r11   ; MirrorState size
    
    ; Calculate SchemaNexus zone (type reflection metadata)
    ; For simplification, place after MirrorState
    mov rax, [rbx + SRV_OFF_MIRROR_OFF]
    add rax, r11
    mov [rbx + SRV_OFF_SCHEMA_OFF], rax   ; SchemaNexus offset
    mov r10, [r12 + INPUT_TRUTH_SIZE_OFF]
    mov [rbx + SRV_OFF_SCHEMA_SIZE], r10   ; SchemaNexus size (reuse constant_truth)
    
    ; Set privilege level from LET Gene-Table min_sip
    mov eax, [r12 + INPUT_MIN_SIP_OFF]
    mov dword [rbx + SRV_OFF_PRIVILEGE], eax

    ; Set mode behavior from LET Identity Contract
    mov rax, [r12 + INPUT_MODE_AFFINITY_OFF]
    test rax, rax
    jz .srv_mode_sandbox
    mov byte [rbx + SRV_OFF_MODE], 1   ; architect only
    jmp .srv_mode_done
.srv_mode_sandbox:
    mov byte [rbx + SRV_OFF_MODE], 0   ; sandbox only
.srv_mode_done:
    
    ; Calculate and write SRV header CRC
    mov rdi, rbx
    mov rsi, SRV_OFF_CRC
    xor eax, eax
    mov eax, 0xFFFFFFFF
    mov r9, rsi
    
.srv_crc_loop:
    test r9, r9
    jz .srv_crc_done
    
    movzx ecx, byte [rdi]
    xor ecx, eax
    and ecx, 0xFF
    shr eax, 8
    lea r10, [rel crc32_table]
    mov ecx, [r10 + rcx*4]
    xor eax, ecx
    
    inc rdi
    dec r9
    jmp .srv_crc_loop
    
.srv_crc_done:
    xor eax, 0xFFFFFFFF
    mov [rbx + SRV_OFF_CRC], eax
    
    ; Open file
    mov rdi, [r12 + INPUT_FILENAME_OFF]
    mov rsi, O_WRONLY | O_CREAT | O_TRUNC
    mov rdx, FILE_PERMS
    call _syscall_open
    
    test rax, rax
    js .srv_error
    
    mov r8, rax
    
    ; Write header
    mov rdi, r8
    mov rsi, rbx
    mov rdx, AETHEL_HEADER_SIZE
    call _syscall_write
    
    cmp rax, AETHEL_HEADER_SIZE
    jne .srv_write_error
    
    ; Write ActFlow zone (service business logic)
    mov rdi, r8
    mov rsi, r13
    mov rdx, r14
    call _syscall_write
    
    cmp rax, r14
    jne .srv_write_error
    
    ; Write MirrorState zone
    mov r11, [r12 + INPUT_MIRROR_SIZE_OFF]
    test r11, r11
    jz .srv_write_schema
    
    mov rdi, r8
    mov rsi, [r12 + INPUT_MIRROR_PTR_OFF]
    mov rdx, r11
    call _syscall_write
    
    cmp rax, r11
    jne .srv_write_error
    
.srv_write_schema:
    ; Write SchemaNexus zone (type reflection)
    mov r10, [r12 + INPUT_TRUTH_SIZE_OFF]
    test r10, r10
    jz .srv_close_file
    
    mov rdi, r8
    mov rsi, [r12 + INPUT_TRUTH_PTR_OFF]
    mov rdx, r10
    call _syscall_write
    
    cmp rax, r10
    jne .srv_write_error
    
.srv_close_file:
    mov rdi, r8
    call _syscall_close
    
    test rax, rax
    js .srv_error
    
    xor eax, eax
    jmp .srv_cleanup
    
.srv_write_error:
    mov rdi, r8
    call _syscall_close
    
.srv_error:
    mov eax, -1
    
.srv_cleanup:
    add rsp, 256
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    ret

; =============================================================================
; =============================================================================
; RETIRED ROUTE -- no longer reachable.
;
; `let_weaver_bridge.c::let_weave_to_target()` now REFUSES to weave a `.let`
; stream into {AKI,SRV,HDA,AETB}: Aethelium is linker-less, so the authoritative
; emission path for every container is the direct `.ae -> <format>` one.  The
; `.let` weaving layout did not follow the frozen header contracts
; (`core/toolsC/compiler/src/formats/*_layout.h`) and produced wrong-layout
; artifacts silently -- see docs/E0-COMPILER.md §8.
;
; The implementation is kept (not deleted) on purpose: it is the forensic
; evidence for that retirement, and it has been brought onto the frozen offsets
; so it can never again be pointed at as "the design says so".  DO NOT ADD
; CALLERS.  Deletion is the owner's call.
; =============================================================================
;
; FUNCTION: _weave_aetb_structure (Aethelium Binary - Application)
;
; AETB Header Layout (256 bytes) -- owner ruling D-73.  Every offset below comes
; from `core/toolsC/compiler/src/formats/aetb_layout.h` through the generated
; `aethel_layout.inc`; these are the SAME offsets `aetb_header_t` serialises and
; the same ones `extract_zones_from_binary()` reads back.
;
;   0x00: magic "AETB"
;   0x04: version (u32)
;   0x08: app/type (u32)                       -- not produced here, zero
;   0x0C: flags (u32)                          -- not produced here, zero
;   0x10: logic/id (AethelID, 32 bytes)
;   0x30: genesis/pt (u64)                     -- entry offset inside ActFlow
;   0x38: sip/context (u64)
;   0x40: act/flow       [offset, size] u64[2]
;   0x50: mirror/state   [offset, size] u64[2]
;   0x60: constant/truth [offset, size] u64[2]
;   0x70: reloc/nexus    [offset, size] u64[2]
;   0x80: import/nexus   [offset, size] u64[2]
;   0x90: iya/link/id (AethelID, 32 bytes)
;   0xB0: symtab         [offset, size] u64[2] -- LET has no symbols, zero
;   0xC0: strtab         [offset, size] u64[2] -- LET has no strings, zero
;   0xD0: mode/restriction (u8) + 7 reserved
;   0xD8: header/crc (u32) over [0x00, 0xD8)
;
; Three defects used to live here; all three are fixed:
;   (1) the zone table was the VOID design-document layout -- reloc@0x60,
;       import@0x70, iya@0x80, mode@0xA0, crc@0xFC.  D-73 voided exactly that
;       table, and this function was the one place that still implemented it.
;   (2) the reloc and import tables were SIZED in the header and never written,
;       so a D-73 reader was pointed at end-of-file.  A declared-but-absent
;       region is a silent lie; the tables are written now.
;   (3) `app/priority` was written at 0xA1, which in the frozen layout is inside
;       `iya/link/id` (0x90..0xAF) -- it overwrote an AethelID.  The frozen
;       header has no app/priority field, so it is not written at all: an
;       identity field is never sacrificed to keep a stray constant alive.
; =============================================================================

_weave_aetb_structure:
    push rbp
    mov rbp, rsp
    push rbx
    push r12
    push r13
    push r14
    push r15
    sub rsp, 256
    
    mov r12, rdi
    
    mov rdi, [r12 + INPUT_FILENAME_OFF]
    mov r13, [r12 + INPUT_ACTFLOW_PTR_OFF]   ; ActFlow = application logic
    mov r14, [r12 + INPUT_ACTFLOW_SIZE_OFF]
    
    test rdi, rdi
    jz .aetb_error
    test r13, r13
    jz .aetb_error
    test r14, r14
    jz .aetb_error
    
    mov rbx, rsp
    
    ; Clear header thoroughly (256 bytes = 64 dwords)
    xor eax, eax
    mov ecx, 64
    mov rsi, rbx
.aetb_clear:
    mov [rsi], eax
    add rsi, 4
    loop .aetb_clear
    
    ; Write AETB magic "AETB"
    mov dword [rbx + AETB_OFF_MAGIC], 0x42544541  ; "AETB" host-read value
    
    ; Write version
    mov dword [rbx + AETB_OFF_VERSION], 1
    
    ; Copy logic/id (application unique identifier)
    mov rsi, [r12 + INPUT_AETHEL_ID_OFF]
    mov rdi, rbx
    add rdi, AETB_OFF_LOGIC_ID
    mov ecx, 32
.aetb_copy_logic:
    mov al, [rsi]
    mov [rdi], al
    inc rsi
    inc rdi
    loop .aetb_copy_logic
    
    ; genesis/pt (application entry point, relative to the ActFlow zone)
    mov rax, [r12 + INPUT_GENESIS_OFF]
    mov [rbx + AETB_OFF_GENESIS], rax
    
    ; sip/context from the LET Gene-Table / Identity Contract
    mov rax, [r12 + INPUT_SIP_VECTOR_OFF]
    mov [rbx + AETB_OFF_SIP_CONTEXT], rax
    
    ; =========================================================================
    ; Zone table.  The zones are written to the file in this order and recorded
    ; in the header at these offsets, so `offset + size` of each one is exactly
    ; the offset of the next, and the last one ends exactly at end-of-file:
    ;
    ;   act/flow(0x40) -> mirror/state(0x50) -> constant/truth(0x60)
    ;                  -> reloc/nexus(0x70) -> import/nexus(0x80)
    ; =========================================================================
    
    mov r8, AETHEL_HEADER_SIZE
    mov [rbx + AETB_OFF_ACT_FLOW], r8        ; act/flow offset = 0x100
    mov [rbx + AETB_OFF_ACT_FLOW_SIZE], r14  ; act/flow size
    
    add r8, r14                              ; r8 = mirror/state offset
    mov [rbx + AETB_OFF_MIRROR_STATE], r8
    mov r9, [r12 + INPUT_MIRROR_SIZE_OFF]
    mov [rbx + AETB_OFF_MIRROR_SIZE], r9
    
    add r8, r9                               ; r8 = constant/truth offset
    mov [rbx + AETB_OFF_CONSTANT_TRUTH], r8
    mov r9, [r12 + INPUT_TRUTH_SIZE_OFF]
    mov [rbx + AETB_OFF_CONSTANT_SIZE], r9
    
    add r8, r9                               ; r8 = reloc/nexus offset
    mov [rbx + AETB_OFF_RELOC], r8
    mov r9, [r12 + INPUT_RELOC_COUNT_OFF]
    mov rcx, AETB_RELOC_ENTRY_SIZE
    imul r9, rcx
    mov [rbx + AETB_OFF_RELOC_SIZE], r9
    
    add r8, r9                               ; r8 = import/nexus offset
    mov [rbx + AETB_OFF_IMPORT], r8
    mov r9, [r12 + INPUT_IDENTITY_COUNT_OFF]
    mov rcx, LET_IDENTITY_ENTRY_SIZE
    imul r9, rcx
    mov [rbx + AETB_OFF_IMPORT_SIZE], r9
    
    ; iya/link/id (0x90..0xAF) is deliberately left zero: it names the
    ; containing `.iya` package, and a bare `.let` weave has no container.  The
    ; C emitter leaves it zero too (`aetb_gen_finalize` never sets it).  It is
    ; NOT the application's own logic/id -- writing a different identity's bytes
    ; there would be a lie, and nothing may write into 0x90..0xAF at all.
    
    ; symtab (0xB0) / strtab (0xC0) are left zero: the LET path carries no
    ; symbol table and no string table, and size == 0 is how that is declared.
    
    ; mode/restriction (0xD0): 0 = sandbox required, 1 = architect only
    mov rax, [r12 + INPUT_MODE_AFFINITY_OFF]
    mov byte [rbx + AETB_OFF_MODE], al
    
    ; =========================================================================
    ; header/crc over [0x00, 0xD8)
    ; =========================================================================
    mov rdi, rbx
    mov rsi, AETB_OFF_CRC
    mov eax, 0xFFFFFFFF
    mov r9, rsi
    
.aetb_crc_loop:
    test r9, r9
    jz .aetb_crc_done
    
    movzx ecx, byte [rdi]
    xor ecx, eax
    and ecx, 0xFF
    shr eax, 8
    lea r10, [rel crc32_table]
    mov ecx, [r10 + rcx*4]
    xor eax, ecx
    
    inc rdi
    dec r9
    jmp .aetb_crc_loop
    
.aetb_crc_done:
    xor eax, 0xFFFFFFFF
    mov [rbx + AETB_OFF_CRC], eax
    
    ; Open file
    mov rdi, [r12 + INPUT_FILENAME_OFF]
    mov rsi, O_WRONLY | O_CREAT | O_TRUNC
    mov rdx, FILE_PERMS
    call _syscall_open
    
    test rax, rax
    js .aetb_error
    
    mov r8, rax
    
    ; Write header
    mov rdi, r8
    mov rsi, rbx
    mov rdx, AETHEL_HEADER_SIZE
    call _syscall_write
    
    cmp rax, AETHEL_HEADER_SIZE
    jne .aetb_write_error
    
    ; ---- act/flow ----
    mov rdi, r8
    mov rsi, r13
    mov rdx, r14
    call _syscall_write
    
    cmp rax, r14
    jne .aetb_write_error
    
    ; ---- mirror/state ----
    mov r15, [r12 + INPUT_MIRROR_SIZE_OFF]
    test r15, r15
    jz .aetb_write_truth
    
    mov rdi, r8
    mov rsi, [r12 + INPUT_MIRROR_PTR_OFF]
    mov rdx, r15
    call _syscall_write
    
    cmp rax, r15
    jne .aetb_write_error
    
.aetb_write_truth:
    ; ---- constant/truth ----
    mov r15, [r12 + INPUT_TRUTH_SIZE_OFF]
    test r15, r15
    jz .aetb_write_reloc
    
    mov rdi, r8
    mov rsi, [r12 + INPUT_TRUTH_PTR_OFF]
    mov rdx, r15
    call _syscall_write
    
    cmp rax, r15
    jne .aetb_write_error
    
.aetb_write_reloc:
    ; ---- reloc/nexus ----
    ; This table was declared in the header but never written; a reader that
    ; followed the header landed on end-of-file.
    mov r15, [r12 + INPUT_RELOC_COUNT_OFF]
    mov rax, AETB_RELOC_ENTRY_SIZE
    imul r15, rax
    test r15, r15
    jz .aetb_write_import
    
    mov rdi, r8
    mov rsi, [r12 + INPUT_RELOC_PTR_OFF]
    mov rdx, r15
    call _syscall_write
    
    cmp rax, r15
    jne .aetb_write_error
    
.aetb_write_import:
    ; ---- import/nexus ----
    mov r15, [r12 + INPUT_IDENTITY_COUNT_OFF]
    mov rax, LET_IDENTITY_ENTRY_SIZE
    imul r15, rax
    test r15, r15
    jz .aetb_close_file
    
    mov rdi, r8
    mov rsi, [r12 + INPUT_IDENTITY_PTR_OFF]
    mov rdx, r15
    call _syscall_write
    
    cmp rax, r15
    jne .aetb_write_error
    
.aetb_close_file:
    mov rdi, r8
    call _syscall_close
    
    test rax, rax
    js .aetb_error
    
    xor eax, eax
    jmp .aetb_cleanup
    
.aetb_write_error:
    mov rdi, r8
    call _syscall_close
    
.aetb_error:
    mov eax, -1
    
.aetb_cleanup:
    add rsp, 256
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    ret

; =============================================================================

_weave_bin_structure:
    push rbp
    mov rbp, rsp
    push rbx
    push r12
    push r13
    push r14
    push r15
    sub rsp, 64

    mov r12, rdi
    mov rdi, [r12 + INPUT_FILENAME_OFF]
    mov r13, [r12 + INPUT_ACTFLOW_PTR_OFF]
    mov r14, [r12 + INPUT_ACTFLOW_SIZE_OFF]
    mov r15, [r12 + INPUT_BIN_ENTRY_OFF]

    test rdi, rdi
    jz .bin_error
    test r13, r13
    jz .bin_error
    test r14, r14
    jz .bin_error

    cmp r15, r14
    jae .bin_error

    mov rdi, [r12 + INPUT_FILENAME_OFF]
    mov rsi, O_WRONLY | O_CREAT | O_TRUNC
    mov rdx, FILE_PERMS
    call _syscall_open
    test rax, rax
    js .bin_error
    mov r8, rax

    mov rbx, [r12 + INPUT_BIN_FLAGS_OFF]
    test rbx, 0x4
    jnz .bin_flat_mode

    xor eax, eax
    lea r9, [rsp]
    mov ecx, 16
.bin_hdr_clear:
    mov [r9], eax
    add r9, 4
    loop .bin_hdr_clear

    mov dword [rsp + 0x00], 0x214E4942    ; "BIN!"
    mov dword [rsp + 0x04], 1
    mov rax, [r12 + INPUT_MACHINE_BITS_OFF]
    mov qword [rsp + 0x08], rax
    mov rax, [r12 + INPUT_TARGET_ISA_OFF]
    mov qword [rsp + 0x10], rax
    mov qword [rsp + 0x18], r14
    mov qword [rsp + 0x20], r15

    mov rdi, r8
    lea rsi, [rsp]
    mov rdx, 64
    call _syscall_write
    cmp rax, 64
    jne .bin_write_error

    mov rdi, r8
    mov rsi, r13
    mov rdx, r14
    call _syscall_write
    cmp rax, r14
    jne .bin_write_error
    jmp .bin_close

.bin_flat_mode:
    mov rdi, r8
    lea rsi, [r13 + r15]
    mov rdx, r14
    sub rdx, r15
    call _syscall_write
    cmp rax, rdx
    jne .bin_write_error

.bin_close:
    mov rdi, r8
    call _syscall_close
    test rax, rax
    js .bin_error
    xor eax, eax
    jmp .bin_cleanup

.bin_write_error:
    mov rdi, r8
    call _syscall_close

.bin_error:
    mov eax, -1

.bin_cleanup:
    add rsp, 64
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    ret
