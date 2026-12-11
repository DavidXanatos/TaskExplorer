//
// The Wine bridge: the part of the helper that runs inside a Wine prefix.
//
// Not a translation unit of its own. It is included by Main.cpp, where it is
// part of the Windows helper, and by WineMain.cpp, which MinGW builds on Linux
// into TaskHelper32/64.exe - the copies a Linux install ships beside its daemon
// so that nothing has to be fetched from a Windows build.
//
// That second build has no phlib, so nothing in here may use it: Win32, the two
// ntdll calls declared by whoever includes this (phnt in Main.cpp, WineNt.h in
// WineMain.cpp), the CRT and CVariant. The includer also provides
// GetTickCount64Compat().
//

//
// One shot: enumerate what Windows sees, write it to stdout, exit.
//
// This runs under Wine, started by the Linux daemon, and it exists because the
// two halves of a Wine process are visible to different observers. /proc knows
// the Linux pid, the memory map and the descriptors; only code running inside
// the prefix can ask wineserver what Windows thinks - and the first thing worth
// asking is which Windows process is which, because the two numbering schemes
// have nothing to do with each other. See NEXT.md 5.16.
//
// stdout rather than the named pipe the rest of this program speaks. A pipe is a
// wineserver object: it exists inside the prefix and a Linux process cannot
// connect to it. A standard output stream is a file descriptor the kernel owns,
// which both sides can hold at once, and it costs no port, no name and no
// authentication of its own - whoever started the process is the only one
// reading it.
//
static CVariant BuildWineProcessList();
static void BuildWineHandles(DWORD Pid, CVariant& Reply);

//
// Framing on the standard streams.
//
// The same shape the pipe server uses - a length and then the packet - but
// blocking and without the overlapped machinery, because these are not pipe
// handles from this program's point of view: they are whatever the parent
// handed us, and it wants a conversation, not a completion port.
//
static bool StdWrite(const CVariant& Variant)
{
    CBuffer Packet;
    Variant.ToPacket(&Packet);

    const uint32 Length = (uint32)Packet.GetSize();
    if (fwrite(&Length, 1, sizeof(Length), stdout) != sizeof(Length))
        return false;
    if (Packet.GetSize() && fwrite(Packet.GetBuffer(), 1, Packet.GetSize(), stdout) != Packet.GetSize())
        return false;

    //
    // Flushed every time. A buffered reply is a reply the other side waits for
    // until this program exits, which for a resident helper is never.
    //
    return fflush(stdout) == 0;
}

static bool StdRead(CVariant& Variant)
{
    uint32 Length = 0;
    if (fread(&Length, 1, sizeof(Length), stdin) != sizeof(Length))
        return false;	// closed: the parent has finished with us

    //
    // A ceiling, because the length arrives from outside this process and a
    // wrong one would otherwise be an allocation the size of whatever it said.
    //
    if (Length == 0 || Length > 0x02000000)
        return false;

    CBuffer Packet(Length);
    if (fread(Packet.GetBuffer(), 1, Length, stdin) != Length)
        return false;
    Packet.SetSize(Length);

    Variant.FromPacket(&Packet);
    return true;
}

//
// A SID as text, and the account it names where there is one.
//
static void WriteSid(CVariant& Entry, const char* KeyText, const char* KeyName, PSID Sid)
{
    if (!Sid || !IsValidSid(Sid))
        return;

    LPWSTR SidText = NULL;
    if (ConvertSidToStringSidW(Sid, &SidText))
    {
        Entry.Write(KeyText, SidText, wcslen(SidText), true);
        LocalFree(SidText);
    }

    if (!KeyName)
        return;

    //
    // The name is a lookup and can fail - an account from another machine, or a
    // well-known sid Wine does not carry. The text form above is always right,
    // so a failed lookup costs a nicety rather than the fact.
    //
    WCHAR Name[256] = L"", Domain[256] = L"";
    DWORD NameLen = 256, DomainLen = 256;
    SID_NAME_USE Use;
    if (LookupAccountSidW(NULL, Sid, Name, &NameLen, Domain, &DomainLen, &Use))
    {
        std::wstring Full = Domain[0] ? (std::wstring(Domain) + L"\\" + Name) : std::wstring(Name);
        Entry.Write(KeyName, Full.c_str(), Full.length(), true);
    }
}

//
// One token, as the program itself sees it.
//
// Under Wine much of this is Wine's own answer rather than a real Windows
// security context - it has no domain, no LSA and no real integrity policy. That
// is not a reason to leave it out: it is exactly what the program running there
// sees and acts on, which is what a task manager is for. It is a reason not to
// dress it up as something else.
//
static CVariant BuildWineToken(DWORD Pid)
{
    CVariant Token;
    Token.BeginMap();

    HANDLE hProcess = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Pid);
    if (!hProcess)
        hProcess = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, Pid);
    if (!hProcess)
    {
        Token.Finish();
        return Token;
    }

    HANDLE hToken = NULL;
    if (!OpenProcessToken(hProcess, TOKEN_QUERY, &hToken))
    {
        CloseHandle(hProcess);
        Token.Finish();
        return Token;
    }

    BYTE Buffer[4096];
    DWORD Length = 0;

    if (GetTokenInformation(hToken, TokenUser, Buffer, sizeof(Buffer), &Length))
        WriteSid(Token, "UserSid", "User", ((PTOKEN_USER)Buffer)->User.Sid);

    if (GetTokenInformation(hToken, TokenOwner, Buffer, sizeof(Buffer), &Length))
        WriteSid(Token, "OwnerSid", "Owner", ((PTOKEN_OWNER)Buffer)->Owner);

    if (GetTokenInformation(hToken, TokenPrimaryGroup, Buffer, sizeof(Buffer), &Length))
        WriteSid(Token, "GroupSid", "Group", ((PTOKEN_PRIMARY_GROUP)Buffer)->PrimaryGroup);

    DWORD Session = 0;
    if (GetTokenInformation(hToken, TokenSessionId, &Session, sizeof(Session), &Length))
        Token.Write("Session", (uint32)Session);

    TOKEN_ELEVATION Elevation = { 0 };
    if (GetTokenInformation(hToken, TokenElevation, &Elevation, sizeof(Elevation), &Length))
        Token.Write("Elevated", Elevation.TokenIsElevated != 0);

    TOKEN_ELEVATION_TYPE ElevationType = TokenElevationTypeDefault;
    if (GetTokenInformation(hToken, TokenElevationType, &ElevationType, sizeof(ElevationType), &Length))
        Token.Write("ElevationType", (sint32)ElevationType);

    //
    // The integrity level is the rid of the last subauthority of its sid, which
    // is the number every Windows tool reports as "medium", "high" and so on.
    //
    if (GetTokenInformation(hToken, TokenIntegrityLevel, Buffer, sizeof(Buffer), &Length))
    {
        PSID Sid = ((PTOKEN_MANDATORY_LABEL)Buffer)->Label.Sid;
        if (Sid && IsValidSid(Sid))
        {
            const UCHAR Count = *GetSidSubAuthorityCount(Sid);
            if (Count)
                Token.Write("Integrity", (uint32)*GetSidSubAuthority(Sid, Count - 1));
        }
    }

    //
    // The groups and the privileges, which are the two lists the token view
    // spends most of its space on. Allocated rather than read into the stack
    // buffer above: a real token has more of both than fits.
    //
    Length = 0;
    GetTokenInformation(hToken, TokenGroups, NULL, 0, &Length);
    if (Length)
    {
        std::vector<BYTE> Groups(Length);
        if (GetTokenInformation(hToken, TokenGroups, Groups.data(), Length, &Length))
        {
            PTOKEN_GROUPS pGroups = (PTOKEN_GROUPS)Groups.data();
            CVariant List;
            List.BeginList();
            for (DWORD i = 0; i < pGroups->GroupCount; i++)
            {
                CVariant Entry;
                Entry.BeginMap();
                WriteSid(Entry, "Sid", "Name", pGroups->Groups[i].Sid);
                Entry.Write("Attributes", (uint32)pGroups->Groups[i].Attributes);
                Entry.Finish();
                List.WriteVariant(Entry);
            }
            List.Finish();
            Token.WriteVariant("Groups", List);
        }
    }

    Length = 0;
    GetTokenInformation(hToken, TokenPrivileges, NULL, 0, &Length);
    if (Length)
    {
        std::vector<BYTE> Privileges(Length);
        if (GetTokenInformation(hToken, TokenPrivileges, Privileges.data(), Length, &Length))
        {
            PTOKEN_PRIVILEGES pPrivileges = (PTOKEN_PRIVILEGES)Privileges.data();
            CVariant List;
            List.BeginList();
            for (DWORD i = 0; i < pPrivileges->PrivilegeCount; i++)
            {
                WCHAR Name[256] = L"";
                DWORD NameLen = 256;
                if (!LookupPrivilegeNameW(NULL, &pPrivileges->Privileges[i].Luid, Name, &NameLen))
                    continue;

                CVariant Entry;
                Entry.BeginMap();
                Entry.Write("Name", Name, wcslen(Name), true);
                Entry.Write("Attributes", (uint32)pPrivileges->Privileges[i].Attributes);
                Entry.Finish();
                List.WriteVariant(Entry);
            }
            List.Finish();
            Token.WriteVariant("Privileges", List);
        }
    }

    Token.Write("Ok", true);

    CloseHandle(hToken);
    CloseHandle(hProcess);

    Token.Finish();
    return Token;
}

//
// The object table of one process, as wineserver keeps it.
//
// None of this is visible from Linux. A Wine process's /proc/<pid>/fd lists the
// descriptors the kernel gave it - the socket to wineserver, the mapped files,
// the pipes - and says nothing about the events, mutexes, keys and sections the
// program itself opened, because those are wineserver objects and the kernel has
// never heard of them. This is the other half of the same process's handles.
//
// The shape is the one Windows uses: enumerate the system's handle table, keep
// the entries belonging to the process asked about, and duplicate each one here
// to ask what it is. There is no way to ask about somebody else's handle
// directly - a handle value only means anything in its own process.
//
// The object manager's type table, in the order it reports it.
//
// Wanted because the handle table carries a type index for every entry, so a
// process whose handles cannot be duplicated can still have its handles typed.
// Only the object *names* need a duplicate, and those are the part Wine will
// not give up for a WoW64 process.
//
// A list rather than a map from index to name, because the index a handle
// carries is not the position here and the two are related by an offset that
// has to be measured - see CalibrateWineTypeOffset.
//
// Empty when the class is not implemented, which is a fact about the host and
// not an error.
//
static std::vector<std::wstring> BuildWineTypeNames()
{
    std::vector<std::wstring> Names;

    ULONG Length = 0x4000;
    for (int Attempt = 0; Attempt < 6; Attempt++)
    {
        PVOID Buffer = malloc(Length);
        if (!Buffer)
            break;

        NTSTATUS Status = NtQueryObject(NULL, ObjectTypesInformation, Buffer, Length, &Length);
        if (NT_SUCCESS(Status))
        {
            const POBJECT_TYPES_INFORMATION pTypes = (POBJECT_TYPES_INFORMATION)Buffer;
            POBJECT_TYPE_INFORMATION pType = (POBJECT_TYPE_INFORMATION)((PUCHAR)pTypes + ALIGN_UP(sizeof(OBJECT_TYPES_INFORMATION), ULONG_PTR));

            for (ULONG i = 0; i < pTypes->NumberOfTypes; i++)
            {
                if (pType->TypeName.Buffer && pType->TypeName.Length)
                    Names.push_back(std::wstring(pType->TypeName.Buffer, pType->TypeName.Length / sizeof(WCHAR)));
                else
                    Names.push_back(std::wstring());

                pType = (POBJECT_TYPE_INFORMATION)((PUCHAR)pType + sizeof(OBJECT_TYPE_INFORMATION) + ALIGN_UP(pType->TypeName.MaximumLength, ULONG_PTR));
            }

            free(Buffer);
            break;
        }

        free(Buffer);
        if (Status != STATUS_INFO_LENGTH_MISMATCH)
            break;

        Length = Length ? Length * 2 : 0x4000;
    }

    return Names;
}

//
// How the handle table's type index relates to the position in that list.
//
// Measured rather than assumed, because the two conventions in use are not
// distinguishable by inspection and the wrong one is not detectably wrong.
// Windows numbers types from two and fills the TypeIndex field of the type
// table to say so. Wine fills that field exactly the same way but numbers its
// *handle* table from the position instead, so taking the field at its word
// names every object as the type two places along: index 13 is a WindowStation
// and the table calls it a Timer, 19 is a Key and the table calls it a File.
// Plausible words, all of them wrong, which is worse than no word at all. Nor
// can the host be asked directly - Wine 11 does not export wine_get_version
// from its PE ntdll, and a check that silently fails would pick the wrong
// convention and look right.
//
// So one of this process's own handles is looked up both ways - by the index
// the table gives it, and by the name the object manager gives it, which needs
// no right at all for a handle we hold ourselves - and the difference between
// the two is the offset. Returns false when no such handle could be matched, in
// which case nothing should be typed from the table at all.
//
static bool CalibrateWineTypeOffset(const std::vector<std::wstring>& Types, PVOID Buffer, bool bExtended, LONG& Offset)
{
    if (Types.empty())
        return false;

    const ULONG_PTR Mine = (ULONG_PTR)GetCurrentProcessId();
    const ULONG_PTR Count = bExtended
        ? (ULONG_PTR)((PSYSTEM_HANDLE_INFORMATION_EX)Buffer)->NumberOfHandles
        : (ULONG_PTR)((PSYSTEM_HANDLE_INFORMATION)Buffer)->NumberOfHandles;

    for (ULONG_PTR i = 0; i < Count; i++)
    {
        HANDLE Value;
        ULONG_PTR Owner;
        ULONG TypeIndex;

        if (bExtended)
        {
            const SYSTEM_HANDLE_TABLE_ENTRY_INFO_EX& Entry = ((PSYSTEM_HANDLE_INFORMATION_EX)Buffer)->Handles[i];
            Value = (HANDLE)Entry.HandleValue;
            Owner = (ULONG_PTR)Entry.UniqueProcessId;
            TypeIndex = Entry.ObjectTypeIndex;
        }
        else
        {
            const SYSTEM_HANDLE_TABLE_ENTRY_INFO& Entry = ((PSYSTEM_HANDLE_INFORMATION)Buffer)->Handles[i];
            Value = (HANDLE)(ULONG_PTR)Entry.HandleValue;
            Owner = (ULONG_PTR)Entry.UniqueProcessId;
            TypeIndex = Entry.ObjectTypeIndex;
        }

        if (Owner != Mine)
            continue;

        //
        // Ours, so it can be named without any right being needed: the type of
        // a handle in this very process is always available.
        //
        BYTE TypeBuffer[1024];
        ULONG Returned = 0;
        if (!NT_SUCCESS(NtQueryObject(Value, ObjectTypeInformation, TypeBuffer, sizeof(TypeBuffer), &Returned)))
            continue;

        const POBJECT_TYPE_INFORMATION pType = (POBJECT_TYPE_INFORMATION)TypeBuffer;
        if (!pType->TypeName.Buffer || !pType->TypeName.Length)
            continue;

        const std::wstring Name(pType->TypeName.Buffer, pType->TypeName.Length / sizeof(WCHAR));
        for (size_t k = 0; k < Types.size(); k++)
        {
            if (_wcsicmp(Types[k].c_str(), Name.c_str()) == 0)
            {
                Offset = (LONG)k - (LONG)TypeIndex;
                return true;
            }
        }
    }

    return false;
}

static void BuildWineHandles(DWORD Pid, CVariant& Reply)
{
    CVariant List;
    List.BeginList();

    //
    // What every type is called, read once. The table is compiled into
    // wineserver and does not change while a prefix is up.
    //
    static const std::vector<std::wstring> TypeNames = BuildWineTypeNames();

    //
    // A handle can be named only by duplicating it here and asking the object
    // manager, and duplicating needs this right on the process that holds it.
    //
    // Not fatal when it is refused. Wine will not grant PROCESS_DUP_HANDLE on a
    // 32-bit process - measured: every 64-bit process in the prefix grants it,
    // the one WoW64 process refuses it with ERROR_ACCESS_DENIED while granting
    // MAXIMUM_ALLOWED, and a 32-bit helper is refused just the same. So the
    // handles are still reported, typed from the table above and without their
    // names, rather than the process appearing to hold nothing at all.
    //
    HANDLE hProcess = Pid ? OpenProcess(PROCESS_DUP_HANDLE, FALSE, Pid) : NULL;
    const DWORD OpenError = (Pid && !hProcess) ? GetLastError() : 0;

    //
    // The extended class first: it reports the object address, the attributes
    // and the type index, and its pid field is pointer sized, which is what a
    // 64-bit prefix needs. The old class is the fallback for a Wine too old to
    // have implemented the extended one - its entry carries a USHORT pid, so a
    // process id above 65535 cannot be matched there and is skipped rather than
    // matched wrongly.
    //
    ULONG Length = 0x10000;
    PVOID Buffer = NULL;
    NTSTATUS Status = STATUS_INFO_LENGTH_MISMATCH;
    bool bExtended = true;

    for (int Attempt = 0; Attempt < 8; Attempt++)
    {
        Buffer = malloc(Length);
        if (!Buffer)
            break;

        Status = NtQuerySystemInformation(SystemExtendedHandleInformation, Buffer, Length, &Length);
        if (NT_SUCCESS(Status))
            break;

        free(Buffer);
        Buffer = NULL;

        if (Status != STATUS_INFO_LENGTH_MISMATCH)
            break;

        Length = Length ? Length * 2 : 0x10000;
    }

    if (!NT_SUCCESS(Status))
    {
        bExtended = false;
        Length = 0x10000;

        for (int Attempt = 0; Attempt < 8; Attempt++)
        {
            Buffer = malloc(Length);
            if (!Buffer)
                break;

            Status = NtQuerySystemInformation(SystemHandleInformation, Buffer, Length, &Length);
            if (NT_SUCCESS(Status))
                break;

            free(Buffer);
            Buffer = NULL;

            if (Status != STATUS_INFO_LENGTH_MISMATCH)
                break;

            Length = Length ? Length * 2 : 0x10000;
        }
    }

    if (!Buffer)
    {
        if (hProcess)
            CloseHandle(hProcess);
        List.Finish();
        Reply.WriteVariant("Handles", List);
        Reply.Write("QueryStatus", (uint32)Status);
        return;
    }

    //
    // And how its positions line up with the indexes the table above uses,
    // which is not the same on every host - see CalibrateWineTypeOffset. Once,
    // and only if it can be established: a guess here would name every object
    // as something it is not.
    //
    static LONG TypeOffset = 0;
    static bool bTypeOffsetKnown = false;
    if (!bTypeOffsetKnown && !TypeNames.empty())
        bTypeOffsetKnown = CalibrateWineTypeOffset(TypeNames, Buffer, bExtended, TypeOffset);

    //
    // Collected first, emitted after.
    //
    // The names cannot all be had in one pass: where the process would not be
    // opened, they have to be borrowed from other holders of the same objects,
    // and which objects those are is only known once the process's own entries
    // have been read.
    //
    struct SWineHandleEntry
    {
        HANDLE      Value;
        ULONG       Access;
        ULONG       Attributes;
        ULONG_PTR   Owner;
        ULONG_PTR   Object;
        ULONG       TypeIndex;
        std::wstring Type;
        std::wstring Name;
    };
    std::vector<SWineHandleEntry> Entries;

    const ULONG_PTR Count = bExtended
        ? (ULONG_PTR)((PSYSTEM_HANDLE_INFORMATION_EX)Buffer)->NumberOfHandles
        : (ULONG_PTR)((PSYSTEM_HANDLE_INFORMATION)Buffer)->NumberOfHandles;

    for (ULONG_PTR i = 0; i < Count; i++)
    {
        SWineHandleEntry E;

        if (bExtended)
        {
            const SYSTEM_HANDLE_TABLE_ENTRY_INFO_EX& Entry =
                ((PSYSTEM_HANDLE_INFORMATION_EX)Buffer)->Handles[i];
            E.Value = (HANDLE)Entry.HandleValue;
            E.Owner = (ULONG_PTR)Entry.UniqueProcessId;
            E.Access = Entry.GrantedAccess;
            E.Attributes = Entry.HandleAttributes;
            E.Object = (ULONG_PTR)Entry.Object;
            E.TypeIndex = Entry.ObjectTypeIndex;
        }
        else
        {
            const SYSTEM_HANDLE_TABLE_ENTRY_INFO& Entry =
                ((PSYSTEM_HANDLE_INFORMATION)Buffer)->Handles[i];
            E.Value = (HANDLE)(ULONG_PTR)Entry.HandleValue;
            E.Owner = (ULONG_PTR)Entry.UniqueProcessId;
            E.Access = Entry.GrantedAccess;
            E.Attributes = Entry.HandleAttributes;
            E.Object = (ULONG_PTR)Entry.Object;
            E.TypeIndex = Entry.ObjectTypeIndex;
        }

        //
        // Pid 0 is not a process here: it means every entry in the table, which
        // is what the -wine-handles diagnostic asks for when it wants to know
        // what a prefix reports at all. The daemon always names a process.
        //
        if (Pid && E.Owner != (ULONG_PTR)Pid)
            continue;

        //
        // The type as the object manager spells it - "Event", "Key", "Mutant" -
        // straight out of the type table, which needs no handle of our own.
        //
        const LONG TypePos = bTypeOffsetKnown ? ((LONG)E.TypeIndex + TypeOffset) : -1;
        if (TypePos >= 0 && TypePos < (LONG)TypeNames.size())
            E.Type = TypeNames[TypePos];

        Entries.push_back(E);
    }

    const ULONG Kept = (ULONG)Entries.size();

    if (hProcess)
    {
        for (size_t i = 0; i < Entries.size(); i++)
        {
            //
            // DUPLICATE_SAME_ACCESS rather than a mask of our own: a handle
            // opened without the rights we would have asked for still answers
            // what follows, and asking for more than the original had fails.
            //
            HANDLE hDup = NULL;
            if (!DuplicateHandle(hProcess, Entries[i].Value, GetCurrentProcess(), &hDup, 0, FALSE, DUPLICATE_SAME_ACCESS))
                continue;

            //
            // The type again, for a host whose type table could not be read or
            // could not be lined up with the handle table's numbering.
            //
            if (Entries[i].Type.empty())
            {
                BYTE TypeBuffer[1024];
                ULONG Returned = 0;
                if (NT_SUCCESS(NtQueryObject(hDup, ObjectTypeInformation, TypeBuffer, sizeof(TypeBuffer), &Returned)))
                {
                    const POBJECT_TYPE_INFORMATION pType = (POBJECT_TYPE_INFORMATION)TypeBuffer;
                    if (pType->TypeName.Buffer && pType->TypeName.Length)
                        Entries[i].Type = std::wstring(pType->TypeName.Buffer, pType->TypeName.Length / sizeof(WCHAR));
                }
            }

            //
            // And its name, which most objects do not have: an unnamed event is
            // the normal case rather than a failure. A file's name is its NT
            // path. This is the part that needs the duplicate.
            //
            BYTE NameBuffer[4096];
            ULONG Returned = 0;
            if (NT_SUCCESS(NtQueryObject(hDup, ObjectNameInformation, NameBuffer, sizeof(NameBuffer), &Returned)))
            {
                const POBJECT_NAME_INFORMATION pName = (POBJECT_NAME_INFORMATION)NameBuffer;
                if (pName->Name.Buffer && pName->Name.Length)
                    Entries[i].Name = std::wstring(pName->Name.Buffer, pName->Name.Length / sizeof(WCHAR));
            }

            CloseHandle(hDup);
        }
    }
    //
    // And where the process would not be opened, the handles stay nameless.
    //
    // The obvious way round it does not exist here. On Windows an object can be
    // recognised across processes by its address, which the handle table
    // reports, so a name could be borrowed from any other process holding the
    // same object - and the shared ones, the desktop, the window station, the
    // pipe to a service, are exactly the ones worth naming. Wine reports that
    // address as zero for every entry, which is a reasonable thing for it to do
    // - they are wineserver's own pointers and no business of a client - but it
    // means two handles to one object cannot be told from two handles to two.
    // Measured before the borrowing was written and again after.
    //
    // So a 32-bit program's objects arrive typed and nameless, and that is as
    // far as this can go without something new from wineserver.
    //

    for (size_t i = 0; i < Entries.size(); i++)
    {
        CVariant Handle;
        Handle.BeginMap();
        Handle.Write("Handle", (uint64)(ULONG_PTR)Entries[i].Value);
        Handle.Write("Owner", (uint64)Entries[i].Owner);
        Handle.Write("Access", (uint32)Entries[i].Access);
        Handle.Write("Attributes", (uint32)Entries[i].Attributes);
        Handle.Write("Object", (uint64)Entries[i].Object);
        Handle.Write("TypeIndex", (uint32)Entries[i].TypeIndex);
        if (!Entries[i].Type.empty())
            Handle.Write("Type", Entries[i].Type.c_str(), Entries[i].Type.length(), true);
        if (!Entries[i].Name.empty())
            Handle.Write("Name", Entries[i].Name.c_str(), Entries[i].Name.length(), true);
        Handle.Finish();
        List.WriteVariant(Handle);
    }

    free(Buffer);
    if (hProcess)
        CloseHandle(hProcess);

    List.Finish();
    Reply.WriteVariant("Handles", List);
    Reply.Write("Total", (uint32)Count);
    Reply.Write("Mine", (uint32)Kept);
    Reply.Write("Extended", bExtended);

    //
    // Said rather than left to be inferred: without it a caller cannot tell a
    // list with no names from a process whose objects are all unnamed.
    //
    if (OpenError)
        Reply.Write("OpenError", (uint32)OpenError);
}
//
// The windows one process has, as Wine's user32 sees them.
//
// A Wine program's top-level window is also an X11 window, so the Linux side is
// not blind to it - but what it can see is the X11 window: its geometry, and
// whatever the toolkit chose to advertise. The class name, the window styles,
// the owner, the HWND the program itself passes around: those are user32's, and
// only something running inside the prefix can ask for them.
//
// Top level only, as the tab shows. A window's children are its own business
// and there can be hundreds of them in one dialog.
//
struct SWineWindowEnum
{
    DWORD Pid;
    CVariant* pList;
};

static BOOL CALLBACK WineWindowProc(HWND hWnd, LPARAM Param)
{
    SWineWindowEnum* pEnum = (SWineWindowEnum*)Param;

    DWORD Pid = 0;
    const DWORD Tid = GetWindowThreadProcessId(hWnd, &Pid);
    // Pid 0 asks for the windows of every process, each with whose it is.
    if (pEnum->Pid && Pid != pEnum->Pid)
        return TRUE;

    CVariant Window;
    Window.BeginMap();
    Window.Write("Wnd", (uint64)(ULONG_PTR)hWnd);
    if (!pEnum->Pid)
        Window.Write("Pid", (uint32)Pid);
    Window.Write("Parent", (uint64)(ULONG_PTR)GetParent(hWnd));
    Window.Write("Thread", (uint32)Tid);

    WCHAR Class[256] = L"";
    if (GetClassNameW(hWnd, Class, 256))
        Window.Write("Class", Class, wcslen(Class), true);

    //
    // Read with a length first, because a window title can be long and because
    // GetWindowTextW on a window belonging to another process is a message send
    // - one that a wedged program never answers. Wine delivers it through
    // wineserver rather than blocking on the peer, so this cannot hang here the
    // way it can on Windows, but the length is worth having anyway.
    //
    const int Length = GetWindowTextLengthW(hWnd);
    if (Length > 0)
    {
        std::vector<WCHAR> Title(Length + 1, 0);
        const int Got = GetWindowTextW(hWnd, &Title[0], Length + 1);
        if (Got > 0)
            Window.Write("Title", &Title[0], (size_t)Got, true);
    }

    Window.Write("Visible", IsWindowVisible(hWnd) != FALSE);
    Window.Write("Enabled", IsWindowEnabled(hWnd) != FALSE);
    Window.Write("Minimized", IsIconic(hWnd) != FALSE);
    Window.Write("Maximized", IsZoomed(hWnd) != FALSE);

    Window.Write("Style", (uint32)GetWindowLongW(hWnd, GWL_STYLE));
    Window.Write("StyleEx", (uint32)GetWindowLongW(hWnd, GWL_EXSTYLE));

    RECT Rect;
    if (GetWindowRect(hWnd, &Rect))
    {
        Window.Write("Left", (sint32)Rect.left);
        Window.Write("Top", (sint32)Rect.top);
        Window.Write("Right", (sint32)Rect.right);
        Window.Write("Bottom", (sint32)Rect.bottom);
    }

    Window.Finish();
    pEnum->pList->WriteVariant(Window);
    return TRUE;
}

static void BuildWineWindows(DWORD Pid, CVariant& Reply, bool bAll = false)
{
    CVariant List;
    List.BeginList();

    if (Pid || bAll)
    {
        SWineWindowEnum Enum;
        Enum.Pid = Pid;
        Enum.pList = &List;
        EnumWindows(WineWindowProc, (LPARAM)&Enum);
    }

    List.Finish();
    Reply.WriteVariant("Windows", List);
}

//
// Acting on a window inside the prefix.
//
// All of it is a message or a call that only user32 can make, and user32 here
// lives in the prefix - so this is the only place any of it can happen. The
// action arrives as a number rather than a name for the same reason everything
// else on this wire does: the words belong to the viewer.
//
// The numbers are CWineWnd::EAction, mirrored rather than included because this
// program does not build against the API layer. Appended to, never reordered:
// a helper is deployed beside a daemon but not necessarily rebuilt with it.
//
enum EWineWindowAction
{
    eWineWndClose = 0,
    eWineWndQuit,
    eWineWndMinimize,
    eWineWndMaximize,
    eWineWndRestore,
    eWineWndBringToFront,
    eWineWndShow,
    eWineWndHide,
    eWineWndEnable,
    eWineWndDisable,
};

static bool DoWineWindowAction(HWND hWnd, uint32 Action)
{
    if (!IsWindow(hWnd))
        return false;

    switch (Action)
    {
    case eWineWndClose:
        //
        // Posted, not sent. A window that is not answering would hold this
        // helper for as long as it stayed that way, and the helper is the only
        // thing the daemon can ask about this prefix.
        //
        return PostMessageW(hWnd, WM_CLOSE, 0, 0) != FALSE;

    case eWineWndQuit:
        return PostMessageW(hWnd, WM_QUIT, 0, 0) != FALSE;

    //
    // Through the window's own thread, not by calling ShowWindow on it here.
    //
    // ShowWindow on another process's window is documented to work and does
    // nothing useful in practice - measured: the call reported success and the
    // window stayed exactly where it was. A system command is the way a window
    // is asked to change its own state from outside; the owning thread does the
    // work, which is the only thread allowed to.
    //
    case eWineWndMinimize:
        return PostMessageW(hWnd, WM_SYSCOMMAND, SC_MINIMIZE, 0) != FALSE;

    case eWineWndMaximize:
        return PostMessageW(hWnd, WM_SYSCOMMAND, SC_MAXIMIZE, 0) != FALSE;

    case eWineWndRestore:
        return PostMessageW(hWnd, WM_SYSCOMMAND, SC_RESTORE, 0) != FALSE;

    //
    // Async, for the same reason: it queues the change on the owning thread
    // rather than waiting for it here.
    //
    case eWineWndShow:
        return ShowWindowAsync(hWnd, SW_SHOW) != FALSE;

    case eWineWndHide:
        return ShowWindowAsync(hWnd, SW_HIDE) != FALSE;

    case eWineWndEnable:
        return EnableWindow(hWnd, TRUE) || TRUE;

    case eWineWndDisable:
        return EnableWindow(hWnd, FALSE) || TRUE;

    case eWineWndBringToFront:
        //
        // Restored first if it is iconic, because a minimized window brought to
        // the front and left minimized is not what anyone meant by it.
        //
        if (IsIconic(hWnd))
            ShowWindow(hWnd, SW_RESTORE);
        return SetForegroundWindow(hWnd) != FALSE;
    }

    return false;
}

//
// Everything this helper can be asked, in one place.
//
static CVariant WineServeCommand(const CVariant& Request)
{
    CVariant Reply;
    Reply.BeginMap();

    CVariant Value;
    std::wstring Command;
    if (Request.Find("Cmd", Value))
        Command = Value.AsStr();

    if (Command == L"Ping")
    {
        Reply.Write("Ok", true);
    }
    else if (Command == L"ProcessList")
    {
        Reply.Write("Ok", true);
        Reply.WriteVariant("Processes", BuildWineProcessList());
    }
    else if (Command == L"Token")
    {
        uint32 Pid = 0;
        if (Request.Find("Pid", Value))
            Pid = Value.To<uint32>();

        Reply.Write("Ok", Pid != 0);
        if (Pid)
            Reply.WriteVariant("Token", BuildWineToken(Pid));
    }
    else if (Command == L"Handles")
    {
        uint32 Pid = 0;
        if (Request.Find("Pid", Value))
            Pid = Value.To<uint32>();

        Reply.Write("Ok", Pid != 0);
        if (Pid)
            BuildWineHandles(Pid, Reply);
    }
    else if (Command == L"Windows")
    {
        uint32 Pid = 0;
        if (Request.Find("Pid", Value))
            Pid = Value.To<uint32>();

        Reply.Write("Ok", Pid != 0);
        if (Pid)
            BuildWineWindows(Pid, Reply);
    }
    else if (Command == L"WindowList")
    {
        //
        // The top-level windows of every process at once: a list of processes
        // with their titles needs one answer, not one per process.
        //
        Reply.Write("Ok", true);
        BuildWineWindows(0, Reply, true);
    }
    else if (Command == L"WindowAction")
    {
        uint64 Wnd = 0;
        uint32 Action = 0;
        if (Request.Find("Wnd", Value))
            Wnd = Value.To<uint64>();
        if (Request.Find("Action", Value))
            Action = Value.To<uint32>();

        const bool bOk = Wnd && DoWineWindowAction((HWND)(ULONG_PTR)Wnd, Action);
        Reply.Write("Ok", bOk);
        if (!bOk)
            Reply.Write("Error", (uint32)GetLastError());
    }
    else
    {
        //
        // Named rather than silent: a helper that is older than the daemon
        // talking to it should say so, not return an empty answer that reads
        // like "there is nothing there".
        //
        Reply.Write("Ok", false);
        Reply.Write("Error", "unknown command");
    }

    Reply.Finish();
    return Reply;
}

//
// The resident mode.
//
// Requests in on stdin, replies out on stdout, one packet each, until the
// parent closes the pipe or nothing arrives for long enough. See NEXT.md 5.16
// for why the standard streams and not the named pipe the rest of this program
// speaks: a Wine pipe is a wineserver object with no name outside the prefix,
// and a Linux process has nothing to connect to.
//
static int RunWineServe(ULONG IdleTimeout)
{
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);

    const HANDLE hStdIn = GetStdHandle(STD_INPUT_HANDLE);
    ULONGLONG LastActivity = GetTickCount64Compat();

    for (;;)
    {
        //
        // Polled rather than blocked on, so that an orphan - a helper whose
        // daemon died without closing anything - does not sit in a prefix for
        // ever. Where the peek is not supported the read below simply blocks,
        // and the parent closing the pipe is what ends it.
        //
        DWORD Available = 0;
        if (PeekNamedPipe(hStdIn, NULL, 0, NULL, &Available, NULL))
        {
            if (!Available)
            {
                if (IdleTimeout && GetTickCount64Compat() - LastActivity > IdleTimeout)
                    break;

                Sleep(50);
                continue;
            }
        }

        CVariant Request;
        try {
            if (!StdRead(Request))
                break;	// the parent is done with us
        } catch (...) {
            break;		// or sent something that is not a packet
        }

        LastActivity = GetTickCount64Compat();

        try {
            if (!StdWrite(WineServeCommand(Request)))
                break;
        } catch (...) {
            break;
        }
    }

    return EXIT_SUCCESS;
}

//
// One window action, asked from a shell.
//
// The same shape as the other two one-shots, and for the same reason: when a
// menu item appears to do nothing, this says whether the prefix refused it or
// whether it never arrived.
//
// %ls throughout these one-shots, not %s: MSVC reads %s in a wide format as a
// wide string and MinGW reads it as a narrow one. %ls means the same to both.
//
static int RunWineWindowAction(HWND hWnd, uint32 Action)
{
    const bool bOk = DoWineWindowAction(hWnd, Action);
    wprintf(L"action %u on %08llx: %ls (error %u)\n", (unsigned)Action,
        (unsigned long long)(ULONG_PTR)hWnd, bOk ? L"ok" : L"failed",
        bOk ? 0u : (unsigned)GetLastError());
    return EXIT_SUCCESS;
}

//
// The windows of one process, asked from a shell.
//
// The same shape as -wine-handles and for the same reason: when a list comes
// back looking wrong, the question is whether the prefix said that or whether
// something between here and the screen changed it.
//
static int RunWineWindows(DWORD Pid)
{
    CVariant Reply;
    Reply.BeginMap();
    BuildWineWindows(Pid, Reply);
    Reply.Finish();

    CVariant List;
    if (!Reply.Find("Windows", List))
    {
        wprintf(L"no reply\n");
        return EXIT_SUCCESS;
    }

    int Count = 0;
    try {
        List.ReadRawList([&](const CVariant& Entry) {
            CVariant Value;
            uint64 Wnd = Entry.Find("Wnd", Value) ? Value.To<uint64>() : 0;
            std::wstring Class = Entry.Find("Class", Value) ? Value.AsStr() : L"";
            std::wstring Title = Entry.Find("Title", Value) ? Value.AsStr() : L"";
            const bool bVisible = Entry.Find("Visible", Value) && Value.To<bool>();
            const bool bEnabled = Entry.Find("Enabled", Value) && Value.To<bool>();
            uint32 Style = Entry.Find("Style", Value) ? Value.To<uint32>() : 0;
            uint32 Thread = Entry.Find("Thread", Value) ? Value.To<uint32>() : 0;

            wprintf(L"%08llx vis=%d en=%d style=%08x thread=%u %-20ls %ls\n",
                (unsigned long long)Wnd, (int)bVisible, (int)bEnabled,
                (unsigned)Style, (unsigned)Thread, Class.c_str(), Title.c_str());
            Count++;
        });
    } catch (...) {}

    wprintf(L"%d windows for pid %u\n", Count, Pid);
    return EXIT_SUCCESS;
}

//
// The same question the resident mode answers, asked from a shell.
//
// Readable rather than packed, because the only reason to run it this way is to
// find out what a prefix actually reports - which is a thing one reads. Pid 0
// means every entry in the table rather than one process's.
//
static int RunWineHandles(DWORD Pid)
{
    CVariant Reply;
    Reply.BeginMap();
    BuildWineHandles(Pid, Reply);
    Reply.Finish();

    CVariant List;
    if (!Reply.Find("Handles", List))
    {
        wprintf(L"no reply\n");
        return EXIT_SUCCESS;
    }

    CVariant Value;
    wprintf(L"table=%u mine=%u openerror=%u status=%08x\n",
        Reply.Find("Total", Value) ? Value.To<uint32>() : 0,
        Reply.Find("Mine", Value) ? Value.To<uint32>() : 0,
        Reply.Find("OpenError", Value) ? Value.To<uint32>() : 0,
        Reply.Find("QueryStatus", Value) ? Value.To<uint32>() : 0);

    int Count = 0;
    try {
        List.ReadRawList([&](const CVariant& Entry) {
            CVariant Value;
            std::wstring Type = Entry.Find("Type", Value) ? Value.AsStr() : L"?";
            std::wstring Name = Entry.Find("Name", Value) ? Value.AsStr() : L"";
            uint64 Handle = Entry.Find("Handle", Value) ? Value.To<uint64>() : 0;
            uint64 Owner = Entry.Find("Owner", Value) ? Value.To<uint64>() : 0;
            uint32 TypeIx = Entry.Find("TypeIndex", Value) ? Value.To<uint32>() : 0;
            uint64 Obj = Entry.Find("Object", Value) ? Value.To<uint64>() : 0;
            wprintf(L"owner=%llu %08llx ti=%u obj=%llx %-16ls %ls\n", (unsigned long long)Owner,
                (unsigned long long)Handle, TypeIx, (unsigned long long)Obj, Type.c_str(), Name.c_str());
            Count++;
        });
    } catch (...) {}

    wprintf(L"%d handles for pid %u\n", Count, Pid);
    return EXIT_SUCCESS;
}

static int RunWineList()
{
    //
    // Binary, or the CRT turns every 0x0A in the packet into a CRLF and the
    // reader gets a corrupted variant with no clue why.
    //
    _setmode(_fileno(stdout), _O_BINARY);

    CBuffer Packet;
    BuildWineProcessList().ToPacket(&Packet);
    fwrite(Packet.GetBuffer(), 1, Packet.GetSize(), stdout);
    fflush(stdout);
    return EXIT_SUCCESS;
}

//
// The Windows process table, as Wine sees it.
//
static CVariant BuildWineProcessList()
{
    CVariant List;
    List.BeginList();

    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot != INVALID_HANDLE_VALUE)
    {
        PROCESSENTRY32W processEntry;
        processEntry.dwSize = sizeof(PROCESSENTRY32W);

        if (Process32FirstW(snapshot, &processEntry))
        {
            do
            {
                CVariant Entry;
                Entry.BeginMap();
                Entry.Write("Pid", (uint32)processEntry.th32ProcessID);
                Entry.Write("ParentPid", (uint32)processEntry.th32ParentProcessID);

                //
                // The full path where it can be had, the bare file name
                // otherwise. The path is what the Linux side matches on - it
                // reads the same string out of /proc/<pid>/cmdline - so a
                // process that will not give it up simply goes unpaired rather
                // than being paired on a name that several processes share.
                //
                WCHAR imagePath[MAX_PATH * 2] = L"";
                DWORD imageChars = MAX_PATH * 2;
                HANDLE processHandle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,
                    FALSE, processEntry.th32ProcessID);
                //
                // When it started, as a FILETIME. Wine's process ids say nothing
                // about the Linux ones, and several processes can run the same
                // image: the order they started in is what tells those apart on
                // the Linux side, which knows it for its processes too.
                //
                ULONGLONG createTime = 0;
                if (processHandle)
                {
                    if (!QueryFullProcessImageNameW(processHandle, 0, imagePath, &imageChars))
                        imagePath[0] = L'\0';
                    FILETIME created, exited, kernel, user;
                    if (GetProcessTimes(processHandle, &created, &exited, &kernel, &user))
                        createTime = ((ULONGLONG)created.dwHighDateTime << 32) | created.dwLowDateTime;
                    CloseHandle(processHandle);
                }

                //
                // utf-8 on the way out. The reader is a Qt program on Linux,
                // where wchar_t is four bytes and here it is two - the same trap
                // the network wire fell into once already.
                //
                const WCHAR* pImage = imagePath[0] ? imagePath : processEntry.szExeFile;
                Entry.Write("Image", pImage, wcslen(pImage), true);
                Entry.Write("Name", processEntry.szExeFile, wcslen(processEntry.szExeFile), true);
                if (createTime)
                    Entry.Write("CreateTime", (uint64)createTime);
                Entry.Finish();

                List.WriteVariant(Entry);
            } while (Process32NextW(snapshot, &processEntry));
        }
        CloseHandle(snapshot);
    }

    List.Finish();
    return List;
}

//
// The command line of the bridge, in one place for both programs that have it.
//
// Kept out of main and free of handlers: everything a mode does that can throw
// stays in that mode's own function. Wine cannot read the unwind information
// MSVC emits for a function that has a handler in it, and an exception thrown
// anywhere below such a function overflows the stack while trying to unwind
// through it - which took every mode of this program down, not only one.
//
static bool IsWineBridgeArg(const char* Arg)
{
    return strncmp(Arg, "-wine-", 6) == 0;
}

static int RunWineBridgeArg(int argc, char* argv[], int i)
{
    if (strcmp(argv[i], "-wine-serve") == 0)
    {
        //
        // Resident: requests on stdin, replies on stdout, until the parent
        // closes the pipe or the idle timeout (milliseconds) runs out.
        //
        ULONG idle = 120000;
        if (i + 1 < argc && argv[i + 1][0] >= '0' && argv[i + 1][0] <= '9')
            idle = atoi(argv[++i]);
        return RunWineServe(idle);
    }
    else if (strcmp(argv[i], "-wine-list") == 0)
    {
        return RunWineList();
    }
    else if (strcmp(argv[i], "-wine-window-action") == 0)
    {
        const ULONG_PTR Wnd = (i + 1 < argc) ? (ULONG_PTR)strtoull(argv[++i], NULL, 16) : 0;
        const uint32 Action = (i + 1 < argc) ? (uint32)atoi(argv[++i]) : 0;
        return RunWineWindowAction((HWND)Wnd, Action);
    }
    else if (strcmp(argv[i], "-wine-windows") == 0)
    {
        return RunWineWindows((i + 1 < argc) ? (DWORD)atoi(argv[++i]) : 0);
    }
    else if (strcmp(argv[i], "-wine-handles") == 0)
    {
        return RunWineHandles((i + 1 < argc) ? (DWORD)atoi(argv[++i]) : 0);
    }

    //
    // A mode this build does not have: the caller is newer than the helper.
    // Said, and failed, rather than falling through to the pipe server.
    //
    fprintf(stderr, "TaskHelper: unknown mode %s\n", argv[i]);
    return EXIT_FAILURE;
}
