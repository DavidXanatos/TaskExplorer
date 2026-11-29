/*
 * Copyright (c) 2022 Winsider Seminars & Solutions, Inc.  All rights reserved.
 *
 * This file is part of System Informer.
 *
 * Authors:
 *
 *     jxy-s   2022-2026
 *
 */

#include <kph.h>

#include <trace.h>

typedef struct _KPH_KNOWN_DLL_EXPORT
{
    PCHAR Name;
    PVOID* Storage;
} KPH_KNOWN_DLL_EXPORT, *PKPH_KNOWN_DLL_EXPORT;

typedef struct _KPH_KNOWN_DLL_INFORMATION
{
    UNICODE_STRING SectionName;
    PVOID* BaseAddressStorage;
    PKPH_KNOWN_DLL_EXPORT Exports;
} KPH_KNOWN_DLL_INFORMATION, *PKPH_KNOWN_DLL_INFORMATION;

KPH_PROTECTED_DATA_SECTION_PUSH();
PVOID KphNtDllBaseAddress = NULL;
PVOID KphNtDllRtlSetBits = NULL;
static KPH_KNOWN_DLL_EXPORT KphpNtDllExports[] =
{
    { "RtlSetBits", &KphNtDllRtlSetBits },
    { NULL, NULL }
};
static KPH_KNOWN_DLL_INFORMATION KphpKnownDllInformation[] =
{
    {
        RTL_CONSTANT_STRING(L"\\KnownDlls\\ntdll.dll"),
        &KphNtDllBaseAddress,
        KphpNtDllExports
    }
};
#if defined(IS_KTE) && defined(_M_ARM64)
//
// N.B. On ARM64 ntdll is an ARM64X image. The memory manager maps it at the
// same base in every process, but in x64 and ARM64EC processes it applies the
// ARM64X dynamic relocations, which (among other things) switch the export
// directory. In those processes RtlSetBits resolves to an x64 entry thunk
// rather than the native routine, and the native routine cannot be used as
// the APC normal routine there. Both addresses are computed here from the
// system space view of the KnownDlls section, never from process memory.
//
static SIZE_T KphpNtDllSizeOfImage = 0;
static ULONG KphpNtDllMachineRva = 0;
static PVOID KphpNtDllRtlSetBitsX64View = NULL;
static WCHAR KphpNtDllFileNameBuffer[MAX_PATH] = { 0 };
static UNICODE_STRING KphpNtDllFileName = { 0, 0, NULL };
#endif
KPH_PROTECTED_DATA_SECTION_POP();

KPH_PAGED_FILE();

#if defined(IS_KTE) && defined(_M_ARM64)
_IRQL_requires_max_(PASSIVE_LEVEL)
_Must_inspect_result_
static NTSTATUS KphpInitializeNtDllInformation(
    _In_ PVOID MappedBase,
    _In_ SIZE_T ViewSize,
    _In_ PVOID UserBaseAddress
    );
#endif

/**
 * \brief Populates known DLL information.
 */
_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS KphInitializeKnownDll(
    VOID
    )
{
    NTSTATUS status;
    HANDLE sectionHandle;
    PVOID sectionObject;
    PVOID baseAddress;
    SIZE_T viewSize;

    KPH_PAGED_CODE_PASSIVE();

    sectionHandle = NULL;
    sectionObject = NULL;
    baseAddress = NULL;

    for (ULONG i = 0; i < ARRAYSIZE(KphpKnownDllInformation); i++)
    {
        PKPH_KNOWN_DLL_INFORMATION info;
        OBJECT_ATTRIBUTES objectAttributes;
        SECTION_IMAGE_INFORMATION sectionImageInfo;
        ULONG addressOfEntryPoint;
        PVOID userBaseAddress;

        if (baseAddress)
        {
            MmUnmapViewInSystemSpace(baseAddress);
            baseAddress = NULL;
        }

        if (sectionObject)
        {
            ObDereferenceObject(sectionObject);
            sectionObject = NULL;
        }

        if (sectionHandle)
        {
            ObCloseHandle(sectionHandle, KernelMode);
            sectionHandle = NULL;
        }

        info = &KphpKnownDllInformation[i];

        NT_ASSERT(info->BaseAddressStorage);

        InitializeObjectAttributes(&objectAttributes,
                                   &info->SectionName,
                                   OBJ_KERNEL_HANDLE | OBJ_DONT_REPARSE,
                                   NULL,
                                   NULL);

        status = ZwOpenSection(&sectionHandle,
                               SECTION_MAP_READ | SECTION_QUERY,
                               &objectAttributes);
        if (!NT_SUCCESS(status))
        {
            KphTracePrint(TRACE_LEVEL_VERBOSE,
                          GENERAL,
                          "ZwOpenSection failed: %!STATUS!",
                          status);


            sectionHandle = NULL;
            goto Exit;
        }

        status = ZwQuerySection(sectionHandle,
                                SectionImageInformation,
                                &sectionImageInfo,
                                sizeof(SECTION_IMAGE_INFORMATION),
                                NULL);
        if (!NT_SUCCESS(status))
        {
            KphTracePrint(TRACE_LEVEL_VERBOSE,
                          GENERAL,
                          "ZwQuerySection failed: %!STATUS!",
                          status);

            goto Exit;
        }

        status = ObReferenceObjectByHandle(sectionHandle,
                                           SECTION_MAP_READ | SECTION_QUERY,
                                           *MmSectionObjectType,
                                           KernelMode,
                                           &sectionObject,
                                           NULL);
        if (!NT_SUCCESS(status))
        {
            KphTracePrint(TRACE_LEVEL_VERBOSE,
                          GENERAL,
                          "ObReferenceObjectByHandle failed: %!STATUS!",
                          status);

            sectionObject = NULL;
            goto Exit;
        }

        viewSize = 0;
        status = MmMapViewInSystemSpace(sectionObject, &baseAddress, &viewSize);
        if (!NT_SUCCESS(status))
        {
            KphTracePrint(TRACE_LEVEL_VERBOSE,
                          GENERAL,
                          "MmMapViewInSystemSpace failed: %!STATUS!",
                          status);

            baseAddress = NULL;
            goto Exit;
        }

        __try
        {
            KPH_IMAGE_NT_HEADERS image;
            PIMAGE_OPTIONAL_HEADER optionalHeader;

            status = KphImageNtHeader(baseAddress, viewSize, &image);
            if (!NT_SUCCESS(status))
            {
                KphTracePrint(TRACE_LEVEL_VERBOSE,
                              GENERAL,
                              "KphImageNtHeader failed: %!STATUS!",
                              status);

                goto Exit;
            }

            optionalHeader = &image.Headers->OptionalHeader;
            addressOfEntryPoint = optionalHeader->AddressOfEntryPoint;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            KphTracePrint(TRACE_LEVEL_VERBOSE,
                          GENERAL,
                          "Failed to read address of entry point.");

            status = GetExceptionCode();
            goto Exit;
        }

        userBaseAddress = Add2Ptr(sectionImageInfo.TransferAddress,
                                  -(LONG64)addressOfEntryPoint);

        *info->BaseAddressStorage = userBaseAddress;

        if (!info->Exports)
        {
            continue;
        }

        for (PKPH_KNOWN_DLL_EXPORT export = info->Exports;
             export->Name != NULL;
             export = export + 1)
        {
            PVOID exportAddress;

            NT_ASSERT(export->Storage);

            __try
            {
                exportAddress = RtlFindExportedRoutineByName(baseAddress,
                                                             export->Name);
                if (!exportAddress)
                {
                    KphTracePrint(TRACE_LEVEL_VERBOSE,
                                  GENERAL,
                                  "Failed to find %hs in %wZ",
                                  export->Name,
                                  &info->SectionName);

                    status = STATUS_NOT_FOUND;
                    goto Exit;
                }
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                KphTracePrint(TRACE_LEVEL_VERBOSE,
                              GENERAL,
                              "Failed to read %hs in %wZ",
                              export->Name,
                              &info->SectionName);

                status = GetExceptionCode();
                goto Exit;
            }

            *export->Storage = Add2Ptr(userBaseAddress,
                                       PtrOffset(baseAddress, exportAddress));
        }

#if defined(IS_KTE) && defined(_M_ARM64)
        if (info->BaseAddressStorage == &KphNtDllBaseAddress)
        {
            status = KphpInitializeNtDllInformation(baseAddress,
                                                    viewSize,
                                                    userBaseAddress);
            if (!NT_SUCCESS(status))
            {
                KphTracePrint(TRACE_LEVEL_ERROR,
                              GENERAL,
                              "KphpInitializeNtDllInformation failed: %!STATUS!",
                              status);

                goto Exit;
            }
        }
#endif
    }

    status = STATUS_SUCCESS;

Exit:

    if (baseAddress)
    {
        MmUnmapViewInSystemSpace(baseAddress);
    }

    if (sectionObject)
    {
        ObDereferenceObject(sectionObject);
    }

    if (sectionHandle)
    {
        ObCloseHandle(sectionHandle, KernelMode);
    }

    return status;
}

#if defined(IS_KTE) && defined(_M_ARM64)
/**
 * \brief Checks that a range lies within an image.
 *
 * \param[in] ImageSize The size of the image.
 * \param[in] Rva The relative virtual address of the range.
 * \param[in] Length The length of the range.
 *
 * \return TRUE if [Rva, Rva + Length) lies within the image.
 */
static BOOLEAN KphpImageRangeValid(
    _In_ SIZE_T ImageSize,
    _In_ ULONG Rva,
    _In_ SIZE_T Length
    )
{
    if (Rva > ImageSize)
    {
        return FALSE;
    }

    return (Length <= (ImageSize - Rva));
}

/**
 * \brief Finds an export by name in a given export directory.
 *
 * \details Unlike RtlFindExportedRoutineByName this takes the export directory
 * explicitly, so it can be used with the alternate ARM64X export directory.
 * Every table is range checked against the image. Forwarders are rejected.
 *
 * \param[in] Base The base of the mapped image.
 * \param[in] ImageSize The size of the mapped image.
 * \param[in] Directory The export directory to search.
 * \param[in] Name The name of the export.
 * \param[out] Rva Receives the relative virtual address of the export.
 *
 * \return Successful or errant status.
 */
_IRQL_requires_max_(APC_LEVEL)
_Must_inspect_result_
static NTSTATUS KphpFindExportRva(
    _In_ PVOID Base,
    _In_ SIZE_T ImageSize,
    _In_ PIMAGE_DATA_DIRECTORY Directory,
    _In_z_ PCSTR Name,
    _Out_ PULONG Rva
    )
{
    PIMAGE_EXPORT_DIRECTORY exportDirectory;
    PULONG names;
    PUSHORT ordinals;
    PULONG functions;
    SIZE_T nameLength;

    KPH_PAGED_CODE();

    *Rva = 0;

    if ((Directory->VirtualAddress == 0) ||
        (Directory->Size < sizeof(IMAGE_EXPORT_DIRECTORY)) ||
        !KphpImageRangeValid(ImageSize,
                             Directory->VirtualAddress,
                             Directory->Size))
    {
        return STATUS_INVALID_IMAGE_FORMAT;
    }

    exportDirectory = Add2Ptr(Base, Directory->VirtualAddress);

    if ((exportDirectory->NumberOfNames > exportDirectory->NumberOfFunctions) ||
        !KphpImageRangeValid(ImageSize,
                             exportDirectory->AddressOfNames,
                             (SIZE_T)exportDirectory->NumberOfNames * sizeof(ULONG)) ||
        !KphpImageRangeValid(ImageSize,
                             exportDirectory->AddressOfNameOrdinals,
                             (SIZE_T)exportDirectory->NumberOfNames * sizeof(USHORT)) ||
        !KphpImageRangeValid(ImageSize,
                             exportDirectory->AddressOfFunctions,
                             (SIZE_T)exportDirectory->NumberOfFunctions * sizeof(ULONG)))
    {
        return STATUS_INVALID_IMAGE_FORMAT;
    }

    names = Add2Ptr(Base, exportDirectory->AddressOfNames);
    ordinals = Add2Ptr(Base, exportDirectory->AddressOfNameOrdinals);
    functions = Add2Ptr(Base, exportDirectory->AddressOfFunctions);
    nameLength = strlen(Name) + 1;

    for (ULONG i = 0; i < exportDirectory->NumberOfNames; i++)
    {
        ULONG functionRva;

        if (!KphpImageRangeValid(ImageSize, names[i], nameLength) ||
            !KphEqualMemory(Add2Ptr(Base, names[i]), (PVOID)Name, nameLength))
        {
            continue;
        }

        if (ordinals[i] >= exportDirectory->NumberOfFunctions)
        {
            return STATUS_INVALID_IMAGE_FORMAT;
        }

        functionRva = functions[ordinals[i]];

        if ((functionRva == 0) || (functionRva >= ImageSize))
        {
            return STATUS_INVALID_IMAGE_FORMAT;
        }

        if ((functionRva >= Directory->VirtualAddress) &&
            ((functionRva - Directory->VirtualAddress) < Directory->Size))
        {
            //
            // Forwarder.
            //
            return STATUS_INVALID_IMAGE_FORMAT;
        }

        *Rva = functionRva;
        return STATUS_SUCCESS;
    }

    return STATUS_NOT_FOUND;
}

/**
 * \brief Checks that an RVA lies within an executable section of an image.
 *
 * \param[in] Base The base of the mapped image.
 * \param[in] ImageSize The size of the mapped image.
 * \param[in] NtHeaders The NT headers of the image.
 * \param[in] Rva The relative virtual address to check.
 *
 * \return TRUE if the RVA is in an executable section.
 */
_IRQL_requires_max_(APC_LEVEL)
static BOOLEAN KphpIsRvaInExecutableSection(
    _In_ PVOID Base,
    _In_ SIZE_T ImageSize,
    _In_ PIMAGE_NT_HEADERS64 NtHeaders,
    _In_ ULONG Rva
    )
{
    PIMAGE_SECTION_HEADER sections;

    KPH_PAGED_CODE();

    sections = IMAGE_FIRST_SECTION(NtHeaders);

    if (!KphpImageRangeValid(ImageSize,
                             (ULONG)PtrOffset(Base, sections),
                             (SIZE_T)NtHeaders->FileHeader.NumberOfSections * sizeof(IMAGE_SECTION_HEADER)))
    {
        return FALSE;
    }

    for (USHORT i = 0; i < NtHeaders->FileHeader.NumberOfSections; i++)
    {
        ULONG size;

        size = sections[i].Misc.VirtualSize;
        if (size == 0)
        {
            size = sections[i].SizeOfRawData;
        }

        if ((Rva >= sections[i].VirtualAddress) &&
            ((Rva - sections[i].VirtualAddress) < size))
        {
            return BooleanFlagOn(sections[i].Characteristics, IMAGE_SCN_MEM_EXECUTE);
        }
    }

    return FALSE;
}

/**
 * \brief Applies one ARM64X fixup to a local copy of a range of the image.
 *
 * \param[in] FixupRva The RVA the fixup applies to.
 * \param[in] FixupType The ARM64X fixup type.
 * \param[in] FixupLength The number of bytes the fixup covers.
 * \param[in] FixupValue The value bytes for a value fixup, otherwise NULL.
 * \param[in] TargetRva The RVA of the local copy.
 * \param[in] TargetLength The length of the local copy.
 * \param[in,out] Target The local copy to apply the fixup to.
 * \param[in,out] Applied Set to TRUE if the fixup overlapped the local copy.
 *
 * \return Successful or errant status.
 */
_IRQL_requires_max_(APC_LEVEL)
_Must_inspect_result_
static NTSTATUS KphpApplyArm64XFixupToRange(
    _In_ ULONG FixupRva,
    _In_ ULONG FixupType,
    _In_ ULONG FixupLength,
    _In_reads_bytes_opt_(FixupLength) PUCHAR FixupValue,
    _In_ ULONG TargetRva,
    _In_ ULONG TargetLength,
    _Inout_updates_bytes_(TargetLength) PUCHAR Target,
    _Inout_ PBOOLEAN Applied
    )
{
    ULONG64 fixupEnd;
    ULONG64 targetEnd;

    KPH_PAGED_CODE();

    fixupEnd = (ULONG64)FixupRva + FixupLength;
    targetEnd = (ULONG64)TargetRva + TargetLength;

    if ((fixupEnd <= TargetRva) || (FixupRva >= targetEnd))
    {
        return STATUS_SUCCESS;
    }

    if ((FixupType == IMAGE_DVRT_ARM64X_FIXUP_TYPE_DELTA) ||
        ((FixupType == IMAGE_DVRT_ARM64X_FIXUP_TYPE_VALUE) && !FixupValue))
    {
        //
        // A pointer delta on the export data directory is not meaningful.
        //
        return STATUS_INVALID_IMAGE_FORMAT;
    }

    for (ULONG i = 0; i < FixupLength; i++)
    {
        ULONG64 rva;

        rva = (ULONG64)FixupRva + i;

        if ((rva < TargetRva) || (rva >= targetEnd))
        {
            continue;
        }

        if (FixupType == IMAGE_DVRT_ARM64X_FIXUP_TYPE_VALUE)
        {
            Target[rva - TargetRva] = FixupValue[i];
        }
        else
        {
            Target[rva - TargetRva] = 0;
        }
    }

    *Applied = TRUE;

    return STATUS_SUCCESS;
}

/**
 * \brief Computes the export directory an ARM64X image presents to x64 and
 * ARM64EC processes.
 *
 * \details The memory manager applies the ARM64X dynamic value relocations
 * when it maps the image into an x64 or ARM64EC process. Here they are applied
 * only to a local copy of the export data directory, using a trusted view of
 * the image. Every structure is range checked and every loop is bounded by the
 * size of the relocation table, which is bounded by the image size.
 *
 * \param[in] Base The base of the mapped image.
 * \param[in] ImageSize The size of the mapped image.
 * \param[in] NtHeaders The NT headers of the image.
 * \param[out] ExportDirectory Receives the alternate export data directory.
 *
 * \return Successful or errant status. STATUS_NOT_SUPPORTED if the image is
 * not an ARM64X image.
 */
_IRQL_requires_max_(APC_LEVEL)
_Must_inspect_result_
static NTSTATUS KphpGetArm64XExportDirectory(
    _In_ PVOID Base,
    _In_ SIZE_T ImageSize,
    _In_ PIMAGE_NT_HEADERS64 NtHeaders,
    _Out_ PIMAGE_DATA_DIRECTORY ExportDirectory
    )
{
    NTSTATUS status;
    PIMAGE_DATA_DIRECTORY loadConfigDirectory;
    PIMAGE_LOAD_CONFIG_DIRECTORY64 loadConfig;
    PIMAGE_SECTION_HEADER sections;
    PIMAGE_DYNAMIC_RELOCATION_TABLE table;
    PUCHAR entries;
    ULONG64 tableRva;
    ULONG targetRva;
    BOOLEAN applied;
    IMAGE_DATA_DIRECTORY directory;

    KPH_PAGED_CODE();

    RtlZeroMemory(ExportDirectory, sizeof(IMAGE_DATA_DIRECTORY));

    if ((NtHeaders->FileHeader.Machine != IMAGE_FILE_MACHINE_ARM64) ||
        (NtHeaders->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) ||
        (NtHeaders->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_LOAD_CONFIG))
    {
        return STATUS_NOT_SUPPORTED;
    }

    loadConfigDirectory = &NtHeaders->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_LOAD_CONFIG];

    if ((loadConfigDirectory->VirtualAddress == 0) ||
        !KphpImageRangeValid(ImageSize,
                             loadConfigDirectory->VirtualAddress,
                             RTL_SIZEOF_THROUGH_FIELD(IMAGE_LOAD_CONFIG_DIRECTORY64,
                                                      DynamicValueRelocTableSection)))
    {
        return STATUS_NOT_SUPPORTED;
    }

    loadConfig = Add2Ptr(Base, loadConfigDirectory->VirtualAddress);

    if ((loadConfig->Size < RTL_SIZEOF_THROUGH_FIELD(IMAGE_LOAD_CONFIG_DIRECTORY64,
                                                     DynamicValueRelocTableSection)) ||
        (loadConfig->CHPEMetadataPointer == 0))
    {
        //
        // Not an ARM64X image, there is no alternate view.
        //
        return STATUS_NOT_SUPPORTED;
    }

    sections = IMAGE_FIRST_SECTION(NtHeaders);

    if ((loadConfig->DynamicValueRelocTableSection == 0) ||
        (loadConfig->DynamicValueRelocTableSection > NtHeaders->FileHeader.NumberOfSections) ||
        !KphpImageRangeValid(ImageSize,
                             (ULONG)PtrOffset(Base, sections),
                             (SIZE_T)NtHeaders->FileHeader.NumberOfSections * sizeof(IMAGE_SECTION_HEADER)))
    {
        return STATUS_INVALID_IMAGE_FORMAT;
    }

    tableRva = sections[loadConfig->DynamicValueRelocTableSection - 1].VirtualAddress;
    tableRva += loadConfig->DynamicValueRelocTableOffset;

    if ((tableRva > MAXULONG) ||
        !KphpImageRangeValid(ImageSize,
                             (ULONG)tableRva,
                             sizeof(IMAGE_DYNAMIC_RELOCATION_TABLE)))
    {
        return STATUS_INVALID_IMAGE_FORMAT;
    }

    table = Add2Ptr(Base, tableRva);

    if ((table->Version != 1) ||
        !KphpImageRangeValid(ImageSize,
                             (ULONG)tableRva + sizeof(IMAGE_DYNAMIC_RELOCATION_TABLE),
                             table->Size))
    {
        return STATUS_INVALID_IMAGE_FORMAT;
    }

    entries = (PUCHAR)(table + 1);
    targetRva = (ULONG)PtrOffset(Base, &NtHeaders->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT]);
    directory = NtHeaders->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    applied = FALSE;

    for (ULONG offset = 0; offset < table->Size;)
    {
        PIMAGE_DYNAMIC_RELOCATION64 relocation;
        PUCHAR blocks;
        ULONG blocksSize;

        if ((table->Size - offset) < sizeof(IMAGE_DYNAMIC_RELOCATION64))
        {
            return STATUS_INVALID_IMAGE_FORMAT;
        }

        relocation = (PIMAGE_DYNAMIC_RELOCATION64)(entries + offset);
        offset += sizeof(IMAGE_DYNAMIC_RELOCATION64);
        blocksSize = relocation->BaseRelocSize;

        if (blocksSize > (table->Size - offset))
        {
            return STATUS_INVALID_IMAGE_FORMAT;
        }

        blocks = entries + offset;
        offset += blocksSize;

        if (relocation->Symbol != IMAGE_DYNAMIC_RELOCATION_ARM64X)
        {
            continue;
        }

        for (ULONG blockOffset = 0; blockOffset < blocksSize;)
        {
            PIMAGE_BASE_RELOCATION block;
            PUSHORT fixups;
            ULONG fixupCount;

            if ((blocksSize - blockOffset) < sizeof(IMAGE_BASE_RELOCATION))
            {
                return STATUS_INVALID_IMAGE_FORMAT;
            }

            block = (PIMAGE_BASE_RELOCATION)(blocks + blockOffset);

            if ((block->SizeOfBlock < sizeof(IMAGE_BASE_RELOCATION)) ||
                (block->SizeOfBlock > (blocksSize - blockOffset)) ||
                ((block->SizeOfBlock % sizeof(USHORT)) != 0))
            {
                return STATUS_INVALID_IMAGE_FORMAT;
            }

            fixups = (PUSHORT)(block + 1);
            fixupCount = ((block->SizeOfBlock - sizeof(IMAGE_BASE_RELOCATION)) / sizeof(USHORT));
            blockOffset += block->SizeOfBlock;

            for (ULONG i = 0; i < fixupCount;)
            {
                USHORT fixup;
                ULONG type;
                ULONG length;
                ULONG64 fixupRva;
                PUCHAR value;

                fixup = fixups[i];

                if (fixup == 0)
                {
                    //
                    // Padding.
                    //
                    i++;
                    continue;
                }

                type = ((fixup >> 12) & 0x3);
                fixupRva = ((ULONG64)block->VirtualAddress + (fixup & 0xfff));
                value = NULL;

                if (type == IMAGE_DVRT_ARM64X_FIXUP_TYPE_ZEROFILL)
                {
                    length = (1ul << ((fixup >> 14) & 0x3));
                    i += 1;
                }
                else if (type == IMAGE_DVRT_ARM64X_FIXUP_TYPE_VALUE)
                {
                    length = (1ul << ((fixup >> 14) & 0x3));

                    if ((length < sizeof(USHORT)) ||
                        ((fixupCount - i - 1) < (length / sizeof(USHORT))))
                    {
                        return STATUS_INVALID_IMAGE_FORMAT;
                    }

                    value = (PUCHAR)&fixups[i + 1];
                    i += (1 + (length / sizeof(USHORT)));
                }
                else if (type == IMAGE_DVRT_ARM64X_FIXUP_TYPE_DELTA)
                {
                    length = sizeof(ULONG64);

                    if ((fixupCount - i - 1) < 1)
                    {
                        return STATUS_INVALID_IMAGE_FORMAT;
                    }

                    i += 2;
                }
                else
                {
                    return STATUS_INVALID_IMAGE_FORMAT;
                }

                if (fixupRva > MAXULONG)
                {
                    return STATUS_INVALID_IMAGE_FORMAT;
                }

                status = KphpApplyArm64XFixupToRange((ULONG)fixupRva,
                                                     type,
                                                     length,
                                                     value,
                                                     targetRva,
                                                     sizeof(IMAGE_DATA_DIRECTORY),
                                                     (PUCHAR)&directory,
                                                     &applied);
                if (!NT_SUCCESS(status))
                {
                    return status;
                }
            }
        }
    }

    if (!applied)
    {
        //
        // The export directory is shared between both views.
        //
        directory = NtHeaders->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    }

    *ExportDirectory = directory;

    return STATUS_SUCCESS;
}

/**
 * \brief Captures the NT path of the native ntdll.dll.
 *
 * \details The name is captured the same way the memory manager reports it for
 * MemoryMappedFilenameInformation, so the two can be compared exactly.
 *
 * \return Successful or errant status.
 */
_IRQL_requires_max_(PASSIVE_LEVEL)
_Must_inspect_result_
static NTSTATUS KphpCaptureNtDllFileName(
    VOID
    )
{
    NTSTATUS status;
    UNICODE_STRING fileName;
    OBJECT_ATTRIBUTES objectAttributes;
    IO_STATUS_BLOCK ioStatusBlock;
    HANDLE fileHandle;
    PFILE_OBJECT fileObject;
    POBJECT_NAME_INFORMATION nameInfo;
    ULONG returnLength;

    KPH_PAGED_CODE_PASSIVE();

    fileHandle = NULL;
    fileObject = NULL;
    nameInfo = NULL;

    RtlInitUnicodeString(&fileName, L"\\SystemRoot\\System32\\ntdll.dll");
    InitializeObjectAttributes(&objectAttributes,
                               &fileName,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE,
                               NULL,
                               NULL);

    status = ZwOpenFile(&fileHandle,
                        FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                        &objectAttributes,
                        &ioStatusBlock,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(status))
    {
        KphTracePrint(TRACE_LEVEL_VERBOSE,
                      GENERAL,
                      "ZwOpenFile failed: %!STATUS!",
                      status);

        fileHandle = NULL;
        goto Exit;
    }

    status = ObReferenceObjectByHandle(fileHandle,
                                       0,
                                       *IoFileObjectType,
                                       KernelMode,
                                       &fileObject,
                                       NULL);
    if (!NT_SUCCESS(status))
    {
        KphTracePrint(TRACE_LEVEL_VERBOSE,
                      GENERAL,
                      "ObReferenceObjectByHandle failed: %!STATUS!",
                      status);

        fileObject = NULL;
        goto Exit;
    }

    returnLength = (sizeof(OBJECT_NAME_INFORMATION) + sizeof(KphpNtDllFileNameBuffer));
    nameInfo = KphAllocatePaged(returnLength, KPH_TAG_KNOWNDLL_NAME);
    if (!nameInfo)
    {
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto Exit;
    }

    status = ObQueryNameString(fileObject, nameInfo, returnLength, &returnLength);
    if (!NT_SUCCESS(status))
    {
        KphTracePrint(TRACE_LEVEL_VERBOSE,
                      GENERAL,
                      "ObQueryNameString failed: %!STATUS!",
                      status);

        goto Exit;
    }

    if ((nameInfo->Name.Length == 0) ||
        (nameInfo->Name.Length > sizeof(KphpNtDllFileNameBuffer)))
    {
        status = STATUS_NAME_TOO_LONG;
        goto Exit;
    }

    RtlCopyMemory(KphpNtDllFileNameBuffer,
                  nameInfo->Name.Buffer,
                  nameInfo->Name.Length);

    KphpNtDllFileName.Buffer = KphpNtDllFileNameBuffer;
    KphpNtDllFileName.Length = nameInfo->Name.Length;
    KphpNtDllFileName.MaximumLength = sizeof(KphpNtDllFileNameBuffer);

    KphTracePrint(TRACE_LEVEL_VERBOSE,
                  GENERAL,
                  "ntdll file name: %wZ",
                  &KphpNtDllFileName);

    status = STATUS_SUCCESS;

Exit:

    if (nameInfo)
    {
        KphFree(nameInfo, KPH_TAG_KNOWNDLL_NAME);
    }

    if (fileObject)
    {
        ObDereferenceObject(fileObject);
    }

    if (fileHandle)
    {
        ObCloseHandle(fileHandle, KernelMode);
    }

    return status;
}

/**
 * \brief Populates the ARM64 specific ntdll information.
 *
 * \details Computes the size of the image, the location of the machine field,
 * and the RtlSetBits export of the x64 view of the ARM64X image. All of it is
 * derived from the system space view of the KnownDlls section. Failing to
 * resolve the x64 view is not fatal, x64 and ARM64EC processes then fail
 * closed in KphGetProcessNtDllRtlSetBits.
 *
 * \param[in] MappedBase The system space view of ntdll.
 * \param[in] ViewSize The size of the system space view.
 * \param[in] UserBaseAddress The base address of ntdll in user mode.
 *
 * \return Successful or errant status.
 */
_IRQL_requires_max_(PASSIVE_LEVEL)
_Must_inspect_result_
static NTSTATUS KphpInitializeNtDllInformation(
    _In_ PVOID MappedBase,
    _In_ SIZE_T ViewSize,
    _In_ PVOID UserBaseAddress
    )
{
    NTSTATUS status;
    NTSTATUS x64ViewStatus;
    ULONG x64ViewRva;

    KPH_PAGED_CODE_PASSIVE();

    x64ViewRva = 0;

    __try
    {
        KPH_IMAGE_NT_HEADERS image;
        PIMAGE_NT_HEADERS64 ntHeaders;
        IMAGE_DATA_DIRECTORY x64ExportDirectory;
        SIZE_T imageSize;

        status = KphImageNtHeader(MappedBase, ViewSize, &image);
        if (!NT_SUCCESS(status))
        {
            KphTracePrint(TRACE_LEVEL_VERBOSE,
                          GENERAL,
                          "KphImageNtHeader failed: %!STATUS!",
                          status);

            return status;
        }

        ntHeaders = image.Headers64;

        if ((ntHeaders->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) ||
            (ntHeaders->FileHeader.Machine != IMAGE_FILE_MACHINE_ARM64) ||
            (ntHeaders->OptionalHeader.SizeOfImage == 0))
        {
            return STATUS_INVALID_IMAGE_FORMAT;
        }

        imageSize = ntHeaders->OptionalHeader.SizeOfImage;
        if (imageSize > ViewSize)
        {
            imageSize = ViewSize;
        }

        KphpNtDllSizeOfImage = ntHeaders->OptionalHeader.SizeOfImage;
        KphpNtDllMachineRva = (ULONG)PtrOffset(MappedBase, &ntHeaders->FileHeader.Machine);

        x64ViewStatus = KphpGetArm64XExportDirectory(MappedBase,
                                                     imageSize,
                                                     ntHeaders,
                                                     &x64ExportDirectory);
        if (NT_SUCCESS(x64ViewStatus))
        {
            x64ViewStatus = KphpFindExportRva(MappedBase,
                                              imageSize,
                                              &x64ExportDirectory,
                                              "RtlSetBits",
                                              &x64ViewRva);
        }

        if (NT_SUCCESS(x64ViewStatus) &&
            !KphpIsRvaInExecutableSection(MappedBase, imageSize, ntHeaders, x64ViewRva))
        {
            x64ViewStatus = STATUS_INVALID_IMAGE_FORMAT;
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        status = GetExceptionCode();

        KphTracePrint(TRACE_LEVEL_VERBOSE,
                      GENERAL,
                      "Failed to read ntdll image: %!STATUS!",
                      status);

        return status;
    }

    if (NT_SUCCESS(x64ViewStatus))
    {
        KphpNtDllRtlSetBitsX64View = Add2Ptr(UserBaseAddress, x64ViewRva);

        KphTracePrint(TRACE_LEVEL_VERBOSE,
                      GENERAL,
                      "RtlSetBits native %p x64 view %p",
                      KphNtDllRtlSetBits,
                      KphpNtDllRtlSetBitsX64View);
    }
    else
    {
        KphTracePrint(TRACE_LEVEL_ERROR,
                      GENERAL,
                      "Failed to resolve RtlSetBits of the ntdll x64 view, "
                      "x64 and ARM64EC processes are not supported: %!STATUS!",
                      x64ViewStatus);
    }

    return KphpCaptureNtDllFileName();
}

/**
 * \brief Resolves the RtlSetBits routine a process can be given as the normal
 * routine of a user mode APC.
 *
 * \details The candidates are computed once from kernel trusted data in
 * KphInitializeKnownDll. This only selects the one matching how ntdll is
 * mapped in the process: native ARM64 and x86 (WoW64) processes map the native
 * view, x64 and ARM64EC processes map the x64 view of the ARM64X image. The
 * mapping is checked through the VAD (image base, image size, file name)
 * before its machine field is read, and the read is probed. The process can
 * only ever select between the two trusted candidates, both of which are
 * code in ntdll.
 *
 * \param[in] ProcessHandle Kernel handle to the process.
 * \param[in] Process The process to resolve RtlSetBits for.
 * \param[out] RtlSetBitsAddress Receives the address of RtlSetBits.
 *
 * \return Successful or errant status.
 */
_IRQL_requires_max_(PASSIVE_LEVEL)
_Must_inspect_result_
NTSTATUS KphGetProcessNtDllRtlSetBits(
    _In_ HANDLE ProcessHandle,
    _In_ PEPROCESS Process,
    _Outptr_result_nullonfailure_ PVOID* RtlSetBitsAddress
    )
{
    NTSTATUS status;
    MEMORY_IMAGE_INFORMATION imageInfo;
    PUNICODE_STRING mappedFileName;
    SIZE_T length;
    PVOID machineAddress;
    USHORT machine;
    KAPC_STATE apcState;

    KPH_PAGED_CODE_PASSIVE();

    *RtlSetBitsAddress = NULL;
    mappedFileName = NULL;

    if (!KphNtDllBaseAddress ||
        !KphNtDllRtlSetBits ||
        !KphpNtDllSizeOfImage ||
        !KphpNtDllMachineRva ||
        !KphpNtDllFileName.Length)
    {
        //
        // Not resolved (yet).
        //
        status = STATUS_DLL_NOT_FOUND;
        goto Exit;
    }

    if ((KphNtDllBaseAddress >= MmHighestUserAddress) ||
        (KphpNtDllMachineRva > (KphpNtDllSizeOfImage - sizeof(USHORT))))
    {
        status = STATUS_INVALID_IMAGE_FORMAT;
        goto Exit;
    }

    status = ZwQueryVirtualMemory(ProcessHandle,
                                  KphNtDllBaseAddress,
                                  MemoryImageInformation,
                                  &imageInfo,
                                  sizeof(imageInfo),
                                  NULL);
    if (!NT_SUCCESS(status))
    {
        KphTracePrint(TRACE_LEVEL_VERBOSE,
                      GENERAL,
                      "ZwQueryVirtualMemory failed: %!STATUS!",
                      status);

        goto Exit;
    }

    if ((imageInfo.ImageBase != KphNtDllBaseAddress) ||
        (imageInfo.SizeOfImage != KphpNtDllSizeOfImage))
    {
        KphTracePrint(TRACE_LEVEL_VERBOSE,
                      GENERAL,
                      "Unexpected image at ntdll base: %p 0x%Ix",
                      imageInfo.ImageBase,
                      imageInfo.SizeOfImage);

        status = STATUS_INVALID_IMAGE_FORMAT;
        goto Exit;
    }

    length = (sizeof(UNICODE_STRING) + KphpNtDllFileName.Length + sizeof(WCHAR));
    mappedFileName = KphAllocatePaged(length, KPH_TAG_KNOWNDLL_NAME);
    if (!mappedFileName)
    {
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto Exit;
    }

    status = ZwQueryVirtualMemory(ProcessHandle,
                                  KphNtDllBaseAddress,
                                  MemoryMappedFilenameInformation,
                                  mappedFileName,
                                  length,
                                  &length);
    if (!NT_SUCCESS(status))
    {
        //
        // N.B. STATUS_BUFFER_OVERFLOW means the name is longer than expected,
        // so it can not match.
        //
        KphTracePrint(TRACE_LEVEL_VERBOSE,
                      GENERAL,
                      "ZwQueryVirtualMemory failed: %!STATUS!",
                      status);

        goto Exit;
    }

    if (!RtlEqualUnicodeString(mappedFileName, &KphpNtDllFileName, TRUE))
    {
        KphTracePrint(TRACE_LEVEL_VERBOSE,
                      GENERAL,
                      "Unexpected image at ntdll base: %wZ",
                      mappedFileName);

        status = STATUS_INVALID_IMAGE_FORMAT;
        goto Exit;
    }

    //
    // The machine field is the only value read from process memory. It is at
    // a fixed, trusted offset in the verified ntdll mapping, and only selects
    // between the trusted candidates below.
    //
    machineAddress = Add2Ptr(KphNtDllBaseAddress, KphpNtDllMachineRva);
    machine = 0;

    KeStackAttachProcess(Process, &apcState);
    status = KphCopyFromMode(&machine, machineAddress, sizeof(USHORT), UserMode);
    KeUnstackDetachProcess(&apcState);

    if (!NT_SUCCESS(status))
    {
        KphTracePrint(TRACE_LEVEL_VERBOSE,
                      GENERAL,
                      "Failed to read ntdll machine: %!STATUS!",
                      status);

        goto Exit;
    }

    if (machine == IMAGE_FILE_MACHINE_ARM64)
    {
        *RtlSetBitsAddress = KphNtDllRtlSetBits;
    }
    else if ((machine == IMAGE_FILE_MACHINE_AMD64) && KphpNtDllRtlSetBitsX64View)
    {
        *RtlSetBitsAddress = KphpNtDllRtlSetBitsX64View;
    }
    else
    {
        KphTracePrint(TRACE_LEVEL_VERBOSE,
                      GENERAL,
                      "Unsupported ntdll view: 0x%04x",
                      machine);

        status = STATUS_NOT_SUPPORTED;
        goto Exit;
    }

    KphTracePrint(TRACE_LEVEL_VERBOSE,
                  GENERAL,
                  "RtlSetBits for process %lu (ntdll view 0x%04x): %p",
                  HandleToULong(PsGetProcessId(Process)),
                  machine,
                  *RtlSetBitsAddress);

    status = STATUS_SUCCESS;

Exit:

    if (mappedFileName)
    {
        KphFree(mappedFileName, KPH_TAG_KNOWNDLL_NAME);
    }

    return status;
}
#endif
