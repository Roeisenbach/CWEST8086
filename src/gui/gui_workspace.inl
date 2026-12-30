// =============================================================================
//  gui_workspace.inl -- the workspace: one folder on disk that holds everything
//
//  Like an editor's open folder. Nothing works without one: every group,
//  zombie and folder of groups is a file or a directory inside it, and every
//  change made in the app is a change on disk -- which Ctrl+Z takes back.
//
//    <workspace>\assembly\<folder...>\<name>1.asm   source -- what the editor edits
//    <workspace>\survivors\<folder...>\<name>1      machine code -- what fights
//    <workspace>\.cwest\workspace.ini               which groups are active, their
//                                                   colours, which files are zombies
//
//  A folder of groups is a directory under both trees, nested as deep as you
//  like. A zombie is a file like a survivor's, in the same folders: one whose
//  name starts with "zom", or one the state file says is one. (A zombies
//  directory from before 1.01, or from the reference engine, is still read; its
//  zombies show at the top and keep their files there until they are moved.)
//
//  The workspace is watched, so files added, removed or edited outside the
//  app (in Explorer, by another editor) show up on their own.
//
//  Included by main.cpp after the editor plumbing and FindOrCreatePlayer.
// =============================================================================
#include <shlobj.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <cstdarg>

// -----------------------------------------------------------------------------
// Filesystem helpers
// -----------------------------------------------------------------------------
static std::string JoinPath(const std::string& a, const std::string& b)
{
    if (a.empty()) return b;
    const char last = a[a.size() - 1];
    return (last == '\\' || last == '/') ? a + b : a + "\\" + b;
}

static std::string ParentDir(const std::string& p)
{
    const size_t s = p.find_last_of("\\/");
    return (s == std::string::npos) ? std::string() : p.substr(0, s);
}

static bool DirExists(const std::string& p)
{
    const DWORD a = GetFileAttributesA(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

static bool PathExists(const std::string& p)
{
    return GetFileAttributesA(p.c_str()) != INVALID_FILE_ATTRIBUTES;
}

static bool EnsureDir(const std::string& p)
{
    return DirExists(p) || CreateDirectoryA(p.c_str(), NULL) != 0;
}

// Creates every missing directory down to p.
static bool EnsureDirs(const std::string& p)
{
    if (p.empty()) return false;
    if (DirExists(p)) return true;
    const std::string up = ParentDir(p);
    if (!up.empty() && up != p && !DirExists(up) && !EnsureDirs(up)) return false;
    return CreateDirectoryA(p.c_str(), NULL) != 0 || DirExists(p);
}

static bool IsHiddenAttr(DWORD a)
{
    return (a & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) != 0;
}

// Every visible plain file directly inside dir, as full paths, sorted.
static std::vector<std::string> ListDirFiles(const std::string& dir)
{
    std::vector<std::string> out;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(JoinPath(dir, "*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (IsHiddenAttr(fd.dwFileAttributes)) continue;          // desktop.ini, Thumbs.db
        out.push_back(JoinPath(dir, fd.cFileName));
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) {
        return ToLower(a) < ToLower(b);
    });
    return out;
}

// The names of the visible directories directly inside dir, sorted.
static std::vector<std::string> ListSubDirs(const std::string& dir)
{
    std::vector<std::string> out;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(JoinPath(dir, "*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (IsHiddenAttr(fd.dwFileAttributes)) continue;
        const std::string n = fd.cFileName;
        if (n == "." || n == ".." || n[0] == '.') continue;      // .git, .cwest and friends
        out.push_back(n);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) {
        return ToLower(a) < ToLower(b);
    });
    return out;
}

static std::string ExtOf(const std::string& fileName)
{
    const size_t d = fileName.find_last_of('.');
    return (d == std::string::npos) ? std::string() : ToLower(fileName.substr(d));
}

static bool WriteBinaryFile(const std::string& path, const std::vector<unsigned char>& b)
{
    std::ofstream f(path.c_str(), std::ios::binary | std::ios::trunc);
    if (!f) return false;
    if (!b.empty()) f.write((const char*)b.data(), (std::streamsize)b.size());
    return (bool)f;
}

static bool ReadFileBytes(const std::string& path, std::string& out)
{
    std::ifstream f(path.c_str(), std::ios::binary);
    if (!f) return false;
    out.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return true;
}

static bool WriteFileBytes(const std::string& path, const std::string& bytes)
{
    std::ofstream f(path.c_str(), std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(bytes.data(), (std::streamsize)bytes.size());
    return (bool)f;
}

// A directory's files with their write times, from the listing itself -- a
// separate GetFileAttributesEx per file made reading a big workspace (and the
// re-read after every save) take most of a second.
struct TimedFile { std::string path; unsigned long long time; };
static std::vector<TimedFile> ListDirFilesTimed(const std::string& dir)
{
    std::vector<TimedFile> out;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileExA(JoinPath(dir, "*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, NULL,
                                FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (IsHiddenAttr(fd.dwFileAttributes)) continue;
        out.push_back({ JoinPath(dir, fd.cFileName),
                        ((unsigned long long)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime });
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return out;
}

static unsigned long long FileTimeOf(const std::string& p)
{
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (p.empty() || !GetFileAttributesExA(p.c_str(), GetFileExInfoStandard, &d)) return 0;
    return ((unsigned long long)d.ftLastWriteTime.dwHighDateTime << 32) | d.ftLastWriteTime.dwLowDateTime;
}

static long long FileSizeOf(const std::string& p)
{
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExA(p.c_str(), GetFileExInfoStandard, &d)) return -1;
    return ((long long)d.nFileSizeHigh << 32) | d.nFileSizeLow;
}

// Sends files and directories to the Windows Recycle Bin, so even a deletion
// the app has forgotten about can still be fished out from there.
static bool SendToRecycleBin(const std::vector<std::string>& paths, HWND owner = NULL)
{
    if (paths.empty()) return true;
    std::string list;
    for (const std::string& p : paths) { list += p; list.push_back('\0'); }
    list.push_back('\0');
    SHFILEOPSTRUCTA op;
    memset(&op, 0, sizeof(op));
    op.hwnd   = owner;
    op.wFunc  = FO_DELETE;
    op.pFrom  = list.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
#ifdef CWEST_TEST_HOOKS
    op.fFlags &= ~FOF_ALLOWUNDO;       // test files are not worth a place in anybody's Recycle Bin
#endif
    const int rc = SHFileOperationA(&op);
    return rc == 0 && !op.fAnyOperationsAborted;
}

// The Recycle Bin can take a second or more, so a deletion hands it the files
// on a thread of its own and the lists change at once. Anything that needs the
// disk settled (bringing files back, a rescan, closing) waits for it first.
static std::thread       g_RecycleThread;
static std::atomic<bool> g_RecycleBusy{false};
static std::atomic<bool> g_RecycleFailed{false};

static void RecycleWait()
{
    if (g_RecycleThread.joinable()) g_RecycleThread.join();
}

static void RecycleInBackground(const std::vector<std::string>& paths)
{
    RecycleWait();
    if (paths.empty()) return;
    g_RecycleBusy.store(true);
    g_RecycleThread = std::thread([paths]() {
        const HRESULT init = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (!SendToRecycleBin(paths, NULL)) g_RecycleFailed.store(true);
        if (SUCCEEDED(init)) CoUninitialize();
        g_RecycleBusy.store(false);
    });
}

static std::wstring AcpToWide(const std::string& s)
{
    const int n = MultiByteToWideChar(CP_ACP, 0, s.c_str(), -1, NULL, 0);
    std::wstring w(n > 0 ? (size_t)(n - 1) : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_ACP, 0, s.c_str(), -1, &w[0], n);
    return w;
}

static std::string WideToAcp(const wchar_t* w)
{
    const int n = WideCharToMultiByte(CP_ACP, 0, w, -1, NULL, 0, NULL, NULL);
    std::string s(n > 0 ? (size_t)(n - 1) : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_ACP, 0, w, -1, &s[0], n, NULL, NULL);
    return s;
}

// The folder picker: the same Explorer dialog the file pickers use (with its
// address bar, favourites and "New folder"), in folder mode. The GUIDs are
// spelled out here so the build needs no extra import library.
static std::string BrowseForFolder(HWND owner, const char* title, const std::string& startIn)
{
    static const CLSID kClsidFileOpenDialog = { 0xDC1C5A9C, 0xE88A, 0x4DDE, { 0xA5, 0xA1, 0x60, 0xF8, 0x2A, 0x20, 0xAE, 0xF7 } };
    static const IID   kIidFileOpenDialog   = { 0xD57C7288, 0xD4AD, 0x4768, { 0xBE, 0x02, 0x9D, 0x96, 0x95, 0x32, 0xD9, 0x60 } };
    static const IID   kIidShellItem        = { 0x43826D1E, 0xE718, 0x42EE, { 0xBC, 0x55, 0xA1, 0xE2, 0x61, 0xC3, 0x7B, 0xFE } };

    const HRESULT init = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    std::string result;
    IFileOpenDialog* dlg = NULL;
    if (SUCCEEDED(CoCreateInstance(kClsidFileOpenDialog, NULL, CLSCTX_INPROC_SERVER, kIidFileOpenDialog, (void**)&dlg)) && dlg)
    {
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        const std::wstring wt = AcpToWide(title);
        dlg->SetTitle(wt.c_str());
        if (!startIn.empty() && DirExists(startIn))
        {
            IShellItem* at = NULL;
            const std::wstring ws = AcpToWide(startIn);
            if (SUCCEEDED(SHCreateItemFromParsingName(ws.c_str(), NULL, kIidShellItem, (void**)&at)) && at)
            {
                dlg->SetFolder(at);
                at->Release();
            }
        }
        if (SUCCEEDED(dlg->Show(owner)))
        {
            IShellItem* item = NULL;
            if (SUCCEEDED(dlg->GetResult(&item)) && item)
            {
                PWSTR p = NULL;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)) && p)
                {
                    result = WideToAcp(p);
                    CoTaskMemFree(p);
                }
                item->Release();
            }
        }
        dlg->Release();
    }
    else
    {
        // very old Windows: the tree dialog
        char buf[MAX_PATH] = "";
        BROWSEINFOA bi;
        memset(&bi, 0, sizeof(bi));
        bi.hwndOwner = owner;
        bi.pszDisplayName = buf;
        bi.lpszTitle = title;
        bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
        LPITEMIDLIST pidl = SHBrowseForFolderA(&bi);
        if (pidl)
        {
            char path[MAX_PATH] = "";
            if (SHGetPathFromIDListA(pidl, path)) result = path;
            CoTaskMemFree(pidl);
        }
    }
    if (SUCCEEDED(init)) CoUninitialize();
    return result;
}

// -----------------------------------------------------------------------------
// Layout and names
// -----------------------------------------------------------------------------
static const char* kAsmDir   = "assembly";
static const char* kSurvDir  = "survivors";
static const char* kZombDir  = "zombies";
static const char* kStateDir = ".cwest";

static bool IsLayoutDirName(const std::string& name)
{
    const std::string n = ToLower(name);
    return n == kAsmDir || n == kSurvDir || n == kZombDir;
}

// A name that has to be a file or directory name: no path separators or the
// characters Windows refuses, no leading/trailing blanks or dots.
static std::string CleanFileName(const std::string& raw)
{
    std::string n;
    for (char ch : raw)
    {
        const unsigned char c = (unsigned char)ch;
        if (c < 32 || strchr("\\/:*?\"<>|", ch)) continue;
        n.push_back(ch);
    }
    while (!n.empty() && (n.back() == ' ' || n.back() == '.')) n.pop_back();
    size_t lead = 0;
    while (lead < n.size() && n[lead] == ' ') lead++;
    n.erase(0, lead);
    if (n.size() > 60) n.resize(60);
    return n;
}

// A folder of groups is a directory, so it cannot be named after one of the
// layout's own three. Empty = unusable.
static std::string CleanFolderName(const std::string& raw)
{
    std::string n = CleanFileName(raw);
    if (n.empty() || n[0] == '.' || IsLayoutDirName(n)) return std::string();
    return n;
}

// A group's files are <name>1 and <name>2, and a name is read back off a file
// by cutting the number and any separator before it -- so a group name cannot
// end in one of those separators, or it would not survive the trip.
static std::string CleanGroupName(const std::string& raw)
{
    std::string n = CleanFileName(raw);
    while (!n.empty() && (n.back() == '_' || n.back() == '-' || n.back() == ' ' || n.back() == '.'))
        n.pop_back();
    if (!n.empty() && n[0] == '.') n.erase(0, 1);
    return n;
}

static bool HasWorkspace() { return !g_App.lastFolder.empty(); }

static std::string WsRoot()
{
    std::string r = g_App.lastFolder;
    while (r.size() > 3 && (r.back() == '\\' || r.back() == '/')) r.pop_back();
    return r;
}

static std::string NativeRel(std::string f)
{
    for (char& c : f) if (c == '/') c = '\\';
    return f;
}

static std::string TreeDir(const char* kind, const std::string& folder)
{
    const std::string d = JoinPath(WsRoot(), kind);
    return folder.empty() ? d : JoinPath(d, NativeRel(folder));
}

static std::string AsmPathFor(const std::string& folder, const std::string& stem)
{
    return JoinPath(TreeDir(kAsmDir, folder), stem + ".asm");
}

static std::string BinPathFor(const std::string& folder, const std::string& stem)
{
    return JoinPath(TreeDir(kSurvDir, folder), stem);
}

static std::string ZombieDir() { return JoinPath(WsRoot(), kZombDir); }   // the old place (see the top)

static std::string ZombieAsmPath(const std::string& folder, const std::string& stem, bool legacy)
{
    return legacy ? JoinPath(ZombieDir(), stem + ".asm") : AsmPathFor(folder, stem);
}
static std::string ZombieBinPath(const std::string& folder, const std::string& stem, bool legacy)
{
    return legacy ? JoinPath(ZombieDir(), stem) : BinPathFor(folder, stem);
}

// A warrior file by where it is, whatever it is taken for.
static std::string DiskKey(const std::string& folder, const std::string& stem, bool legacy = false)
{
    return (legacy ? "\x01|" : ToLower(folder) + "|") + ToLower(stem);
}

// The file stem of a group's survivor: "Phoenix" -> "Phoenix1", but "Bot7" ->
// "Bot7_1", because "Bot71" would read back as survivor 71 of "Bot".
static std::string SurvivorStem(const std::string& group, int slot)
{
    const bool digit = !group.empty() && isdigit((unsigned char)group.back());
    return group + (digit ? "_" : "") + std::to_string(slot + 1);
}

// -----------------------------------------------------------------------------
// Selection kept across changes to the lists
//
// Refs are indices; anything that adds, removes or reorders groups, zombies or
// folders remembers the selection by identity first and finds it again after.
// -----------------------------------------------------------------------------
static RefKey KeyOfRef(const Ref& r)
{
    RefKey k;
    if (IsFolderRef(r))
    {
        if (r.slot < (int)g_App.folders.size()) { k.kind = 2; k.folder = g_App.folders[r.slot].path; }
        return k;
    }
    if (IsZombieRef(r))
    {
        if (r.slot < (int)g_App.zombies.size()) 
        {
            const Zombie& z = g_App.zombies[r.slot];
            k.kind = 1; k.folder = z.folder; k.name = z.sv.name; k.slot = z.legacy ? 1 : 0;
        }
        return k;
    }
    if (r.player >= 0 && r.player < (int)g_App.players.size())
    {
        k.kind = 0;
        k.folder = g_App.players[r.player].folder;
        k.name = g_App.players[r.player].name;
        k.slot = r.slot;
    }
    return k;
}

static Ref RefOfKey(const RefKey& k)
{
    Ref r;
    if (k.kind == 2)
    {
        const int fi = FolderIndex(k.folder);
        if (fi >= 0) { r.player = kFolderPlayer; r.slot = fi; }
    }
    else if (k.kind == 1)
    {
        for (int zi = 0; zi < (int)g_App.zombies.size(); zi++)
        {
            const Zombie& z = g_App.zombies[zi];
            if (z.legacy == (k.slot == 1) && ToLower(z.sv.name) == ToLower(k.name) && ToLower(z.folder) == ToLower(k.folder))
            { r.player = kZombiePlayer; r.slot = zi; break; }
        }
    }
    else if (k.kind == 0)
    {
        for (int p = 0; p < (int)g_App.players.size(); p++)
            if (ToLower(g_App.players[p].name) == ToLower(k.name) &&
                ToLower(g_App.players[p].folder) == ToLower(k.folder))
            { r.player = p; r.slot = k.slot; break; }
    }
    return r;
}

struct SelectionMemo { std::vector<RefKey> sel; RefKey anchor, open; };

static SelectionMemo RememberSelection()
{
    SelectionMemo m;
    for (const Ref& r : g_App.selection) m.sel.push_back(KeyOfRef(r));
    m.anchor = KeyOfRef(g_App.anchor);
    m.open = KeyOfRef(g_App.open);
    return m;
}

static void CloseEditorBuffer()
{
    g_App.open = Ref();
    g_App.editor.SetText("");
    g_App.editor.SetReadOnly(true);
}

static void RestoreSelection(const SelectionMemo& m)
{
    g_App.selection.clear();
    for (const RefKey& k : m.sel)
    {
        const Ref r = RefOfKey(k);
        if (r.Valid() && !IsSelected(r)) g_App.selection.push_back(r);
    }
    g_App.anchor = RefOfKey(m.anchor);
    if (m.open.kind < 0) return;
    const Ref open = RefOfKey(m.open);
    const Survivor* s = SurvivorAt(open);
    if (open.Valid() && s && s->present) g_App.open = open;
    else                                 CloseEditorBuffer();
}

// Selects exactly these, and opens the first survivor among them.
static void SelectKeys(const std::vector<RefKey>& keys, bool openFirst)
{
    g_App.selection.clear();
    for (const RefKey& k : keys)
    {
        const Ref r = RefOfKey(k);
        if (r.Valid() && !IsSelected(r)) g_App.selection.push_back(r);
    }
    if (g_App.selection.empty()) return;
    g_App.anchor = g_App.selection.back();
    if (!openFirst) return;
    for (const Ref& r : g_App.selection)
    {
        if (IsFolderRef(r)) continue;
        Ref t = r;
        if (!IsZombieRef(t) && t.slot < 0) t.slot = g_App.players[t.player].FirstLoaded();
        if (SurvivorAt(t)) { OpenInEditor(t); break; }
    }
}

// Unfolds a folder and every folder it is inside, so whatever is in it shows.
static void RevealFolder(const std::string& path)
{
    for (std::string p = path; !p.empty(); p = FolderParent(p))
    {
        const int fi = FolderIndex(p);
        if (fi >= 0) g_App.folders[fi].collapsed = false;
    }
}

// Starts typing a new name into a row of the groups bar (F2).
static void BeginInlineRename(const Ref& r)
{
    const RefKey k = KeyOfRef(r);
    if (k.kind < 0 || (k.kind == 0 && k.slot >= 0)) { g_Rename = InlineRename(); return; }
    g_Rename = InlineRename();
    g_Rename.key = k;
    g_Rename.active = true;
    g_Rename.focus = true;
    const std::string cur = k.kind == 2 ? FolderLeaf(k.folder) : k.name;
    snprintf(g_Rename.buf, sizeof(g_Rename.buf), "%s", cur.c_str());
}

static bool RenamingRef(const Ref& r)
{
    if (!g_Rename.active) return false;
    const RefKey k = KeyOfRef(r);
    return k.kind == g_Rename.key.kind && ToLower(k.folder) == ToLower(g_Rename.key.folder) &&
           ToLower(k.name) == ToLower(g_Rename.key.name) && (k.kind != 1 || k.slot == g_Rename.key.slot);
}

// -----------------------------------------------------------------------------
// The safe room: every change to the files, kept so it can be taken back
//
// A FileStep says what to do to the disk to get from here to there -- so the one
// that undoes an operation, and the one that does it again, are the same kind of
// thing, and carrying a step out hands back its opposite. Deleted files are kept
// here whole (and go to the Recycle Bin as well).
// -----------------------------------------------------------------------------
struct FileBlob { std::string path; std::string bytes; };
struct FileMove { std::string from, to; };
struct FileStep
{
    std::string what;                      // the operation, for the status line
    std::vector<std::string> mkdirs;       // made first
    std::vector<FileMove>    moves;        // files or whole directories, in this order
    std::vector<FileBlob>    writes;       // files that come back
    std::vector<std::string> removes;      // files that go (to the Recycle Bin)
    std::vector<std::string> rmdirs;       // directories that go, if nothing is left in them
    std::vector<std::string> rereads;      // files that stay, but as something else (zombie / survivor)
    std::string state;                     // WsStateText for the rows that come back: colours, what is active
    bool Empty() const
    {
        return mkdirs.empty() && moves.empty() && writes.empty() && removes.empty() && rmdirs.empty() && rereads.empty();
    }
};
static std::vector<FileStep> g_Undo, g_Redo;
static const size_t kUndoSteps = 100;

// While an operation runs, what it does to the disk is noted here -- as the
// step that would undo it.
static FileStep* g_Rec = nullptr;
static void RecMove(const std::string& from, const std::string& to)
{
    if (g_Rec) g_Rec->moves.insert(g_Rec->moves.begin(), FileMove{ to, from });
}
static void RecCreated(const std::string& path)
{
    if (g_Rec && std::find(g_Rec->removes.begin(), g_Rec->removes.end(), path) == g_Rec->removes.end()) g_Rec->removes.push_back(path);
}
static void RecRemovedDir(const std::string& dir) { if (g_Rec) g_Rec->mkdirs.insert(g_Rec->mkdirs.begin(), dir); }

// EnsureDirs, noting each directory it had to make.
static bool MakeDirs(const std::string& p, std::vector<std::string>* made = nullptr)
{
    if (p.empty()) return false;
    if (DirExists(p)) return true;
    const std::string up = ParentDir(p);
    if (!up.empty() && up != p && !DirExists(up) && !MakeDirs(up, made)) return false;
    if (CreateDirectoryA(p.c_str(), NULL) == 0) return DirExists(p);
    std::vector<std::string>* note = made ? made : (g_Rec ? &g_Rec->rmdirs : nullptr);
    if (note) note->insert(note->begin(), p);         // innermost first, the order to remove them in
    return true;
}

static std::string g_LastFolder;          // where the last deleted thing was: a paste goes there

static void ClearWorkspace()
{
    g_App.players.clear();
    g_App.folders.clear();
    MarkFoldersChanged();
    MarkPlayersChanged();
    g_App.zombies.clear();
    g_App.selection.clear();
    g_App.anchor = Ref();
    CloseEditorBuffer();
    g_App.inspectWarrior = -1;
    g_App.game.clear();
    g_Rename = InlineRename();
    g_LastFolder.clear();
}

// -----------------------------------------------------------------------------
// Reading the workspace
// -----------------------------------------------------------------------------
struct DiskEntry
{
    std::string folder, stem, asmPath, binPath;
    unsigned long long asmTime = 0, binTime = 0;
    bool zombie = false, legacy = false;                 // legacy: in the old zombies directory
};

// One directory of both trees: its warriors (paired by file stem), then every
// directory under it, as folders of groups.
static void ScanTree(const std::string& folder, std::vector<std::string>& folders,
                     std::vector<DiskEntry>& out, int depth)
{
    const std::string aDir = TreeDir(kAsmDir, folder), sDir = TreeDir(kSurvDir, folder);
    std::map<std::string, DiskEntry> here;               // by lower-case stem, so sorted
    for (const TimedFile& f : ListDirFilesTimed(sDir))
    {
        const std::string fn = FileNameOf(f.path);
        if (!ExtOf(fn).empty()) continue;                // machine code has no extension
        DiskEntry& e = here[ToLower(fn)];
        if (e.stem.empty()) { e.stem = fn; e.folder = folder; }
        e.binPath = f.path;
        e.binTime = f.time;
    }
    for (const TimedFile& f : ListDirFilesTimed(aDir))
    {
        const std::string fn = FileNameOf(f.path);
        if (ExtOf(fn) != ".asm") continue;
        const std::string stem = StemOf(fn);
        DiskEntry& e = here[ToLower(stem)];
        if (e.stem.empty()) { e.stem = stem; e.folder = folder; }
        e.asmPath = f.path;
        e.asmTime = f.time;
    }
    for (auto& kv : here) out.push_back(kv.second);
    if (depth >= 12) return;

    std::vector<std::string> subs = ListSubDirs(sDir);
    for (const std::string& s : ListSubDirs(aDir))
    {
        bool have = false;
        for (const std::string& t : subs) if (ToLower(t) == ToLower(s)) have = true;
        if (!have) subs.push_back(s);
    }
    std::sort(subs.begin(), subs.end(), [](const std::string& a, const std::string& b) {
        return ToLower(a) < ToLower(b);
    });
    for (const std::string& sub : subs)
    {
        if (CleanFolderName(sub) != sub) continue;       // a name we could not make again
        const std::string child = FolderJoin(folder, sub);
        folders.push_back(child);
        ScanTree(child, folders, out, depth + 1);
    }
}

// The old zombies directory, when there is one.
static void ScanZombies(std::vector<DiskEntry>& out)
{
    const std::string z = ZombieDir();
    std::map<std::string, DiskEntry> here;
    for (const std::string& p : ListDirFiles(z))
    {
        const std::string fn = FileNameOf(p), ext = ExtOf(fn);
        if (ext.empty())
        {
            DiskEntry& e = here[ToLower(fn)];
            if (e.stem.empty()) e.stem = fn;
            e.binPath = p;
            e.binTime = FileTimeOf(p);
        }
        else if (ext == ".asm")
        {
            DiskEntry& e = here[ToLower(StemOf(fn))];
            if (e.stem.empty()) e.stem = StemOf(fn);
            e.asmPath = p;
            e.asmTime = FileTimeOf(p);
        }
    }
    for (auto& kv : here)
    {
        kv.second.zombie = kv.second.legacy = true;
        out.push_back(kv.second);
    }
}

// Fills a survivor from its files. The source is what a human edits, so where
// both exist it wins -- but machine code is only ever rewritten from source
// that assembles cleanly, and source is only written for machine code that
// has none, and only when it reads back to exactly the same bytes.
static void LoadSurvivorFromDisk(Survivor& sv, const DiskEntry& e,
                                 const std::string& asmIfNone, const std::string& binIfNone, bool allowWrites)
{
    const bool keepEnabled = sv.present ? sv.enabled : true;
    sv = Survivor();
    sv.name    = e.stem;
    sv.asmPath = e.asmPath.empty() ? asmIfNone : e.asmPath;
    sv.binPath = e.binPath.empty() ? binIfNone : e.binPath;
    sv.present = true;
    sv.enabled = keepEnabled;
    sv.dirty   = false;

    std::vector<unsigned char> disk;
    const bool haveBin = !e.binPath.empty() && ReadBinaryFile(e.binPath, disk);
    if (haveBin && disk.size() > 512) disk.resize(512);      // WarriorRepository.MAX_WARRIOR_SIZE

    std::string text;
    if (!e.asmPath.empty() && ReadTextFile(e.asmPath, text))
    {
        sv.code = text;
        sv.asmTime = e.asmTime;
        ReassembleSurvivor(sv);
        if (haveBin) sv.binTime = e.binTime;
        if (allowWrites && g_App.folderAssemble && sv.asmOk && !sv.bin.empty() && (!haveBin || disk != sv.bin))
            if (EnsureDirs(ParentDir(sv.binPath)) && WriteBinaryFile(sv.binPath, sv.bin))
                sv.binTime = FileTimeOf(sv.binPath);
    }
    else if (haveBin)
    {
        ListSurvivor(sv, disk);                 // real disassembly, labels and all
        sv.binTime = e.binTime;
        if (allowWrites && g_App.folderDisassemble && sv.asmOk && sv.bin == disk)
            if (EnsureDirs(ParentDir(sv.asmPath)) && WriteTextFile(sv.asmPath, sv.code))
                sv.asmTime = FileTimeOf(sv.asmPath);
    }
}

// Where a survivor file of `folder` lands among the groups: "<base>1" and
// "<base>2" are one group's two survivors. `loaded` is the survivor already
// read from the entry's files.
static void PlaceDiskEntry(const DiskEntry& e, Survivor&& loaded)
{
    std::string base; int index = 0;
    SplitIndexedStem(e.stem, base, index);
    int pi = FindOrCreatePlayer(base, e.folder);
    int slot = (index >= 1 && index <= kSlotCount) ? index - 1 : -1;
    if (slot < 0 || g_App.players[pi].slots[slot].present)
    {
        slot = -1;
        for (int s = 0; s < kSlotCount; s++)
            if (!g_App.players[pi].slots[s].present) { slot = s; break; }
    }
    if (slot < 0)
    {
        // both slots taken: an overflow group, so nothing is silently dropped
        pi = FindOrCreatePlayer(base + " (2)", e.folder);
        slot = 0;
        for (int s = 0; s < kSlotCount; s++)
            if (!g_App.players[pi].slots[s].present) { slot = s; break; }
    }
    g_App.players[pi].slots[slot] = std::move(loaded);
}

// Reads every entry -- the files, and the assembling or listing that makes the
// other half -- on all cores at once. That is nearly all of the time it takes
// to open a workspace, and each file is its own business: nothing here touches
// the groups, only the entry's own files.
static std::vector<Survivor> ReadDiskEntries(const std::vector<DiskEntry>& entries, bool allowWrites)
{
    std::vector<Survivor> out(entries.size());
    std::atomic<size_t> next(0);
    auto work = [&]() {
        for (;;)
        {
            const size_t i = next.fetch_add(1);
            if (i >= entries.size()) break;
            const DiskEntry& e = entries[i];
            LoadSurvivorFromDisk(out[i], e, ZombieAsmPath(e.folder, e.stem, e.legacy),
                                 ZombieBinPath(e.folder, e.stem, e.legacy), allowWrites);
        }
    };
    int n = (int)std::thread::hardware_concurrency();
    n = ImClamp(n, 1, 32);
    if (entries.size() < 16) n = 1;
    std::vector<std::thread> helpers;
    for (int t = 1; t < n && t < (int)entries.size(); t++) helpers.emplace_back(work);
    work();
    for (std::thread& t : helpers) t.join();
    return out;
}

static bool HeavyByName(const std::string& stem)
{
    // a trailing "h" is how the reference repository marks the heavy kind
    return !stem.empty() && tolower((unsigned char)stem.back()) == 'h';
}

static void PlaceZombie(const DiskEntry& e, Survivor&& loaded)
{
    Zombie z;
    z.speed  = g_App.zombieSpeed;
    z.name   = e.stem;
    z.folder = e.folder;
    z.legacy = e.legacy;
    z.heavy  = HeavyByName(e.stem);
    z.tint   = kPlayerTints[(g_App.zombies.size() + 3) % (sizeof(kPlayerTints) / sizeof(kPlayerTints[0]))];
    z.sv     = std::move(loaded);
    g_App.zombies.push_back(std::move(z));
    MarkPlayersChanged();
}

static void PlaceDiskEntries(const std::vector<DiskEntry>& entries, bool allowWrites)
{
    std::vector<Survivor> loaded;
    { PERF("o.read"); loaded = ReadDiskEntries(entries, allowWrites); }
    // numbered files claim their slots before unnumbered ones take what is free
    for (int pass = 0; pass < 2; pass++)
        for (size_t i = 0; i < entries.size(); i++)
        {
            const DiskEntry& e = entries[i];
            if (e.zombie) { if (pass == 0) PlaceZombie(e, std::move(loaded[i])); continue; }
            std::string base; int index = 0;
            SplitIndexedStem(e.stem, base, index);
            const bool numbered = (index >= 1 && index <= kSlotCount);
            if (numbered == (pass == 0)) PlaceDiskEntry(e, std::move(loaded[i]));
        }
}

// -----------------------------------------------------------------------------
// Writing a survivor
// -----------------------------------------------------------------------------
// Source to its .asm, and -- when it assembles -- machine code to its binary.
// Source that does not assemble is saved, but the machine code on disk is left
// alone, so the survivor still counts as having unsaved changes.
static bool WriteSurvivorFiles(Survivor& sv)
{
    if (sv.asmPath.empty() && sv.binPath.empty()) return false;
    bool ok = true;
    if (!sv.asmPath.empty())
    {
        // Source on disk this survivor never read is somebody's own file: keep
        // a copy before writing over it.
        if (sv.asmTime == 0 && PathExists(sv.asmPath))
        {
            std::string existing;
            if (ReadTextFile(sv.asmPath, existing) && existing != sv.code && !PathExists(sv.asmPath + ".bak"))
                WriteTextFile(sv.asmPath + ".bak", existing);
        }
        ok = EnsureDirs(ParentDir(sv.asmPath)) && WriteTextFile(sv.asmPath, sv.code);
        if (ok) sv.asmTime = FileTimeOf(sv.asmPath);
    }
    const bool binToo = sv.asmOk && !sv.bin.empty() && !sv.binPath.empty();
    if (ok && binToo)
    {
        ok = EnsureDirs(ParentDir(sv.binPath)) && WriteBinaryFile(sv.binPath, sv.bin);
        if (ok) sv.binTime = FileTimeOf(sv.binPath);
    }
    sv.dirty = !ok || !binToo;
    return ok;
}

// -----------------------------------------------------------------------------
// Workspace state: .cwest\workspace.ini
// -----------------------------------------------------------------------------
static std::string g_WsStateWritten;      // what is on disk, so an unchanged state is not rewritten
static double      g_WsStateCheckAt = 0.0;

static std::string WsStatePath()
{
    return JoinPath(JoinPath(WsRoot(), kStateDir), "workspace.ini");
}

static std::string NoTabs(std::string s)
{
    for (char& c : s) if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    return s;
}

static std::string WsStateText()
{
    std::string s = "# CWEST8086 workspace: which groups are active, their colours, which files are zombies\n";
    char buf[96];
    for (const GroupFolder& f : g_App.folders)
        s += "folder\t" + f.path + "\t" + (f.collapsed ? "1" : "0") + "\n";
    for (const Player& pl : g_App.players)
    {
        int bits = 0;
        for (int k = 0; k < kSlotCount; k++) if (pl.slots[k].enabled) bits |= 1 << k;
        snprintf(buf, sizeof(buf), "\t%d\t%d\t%u\t%u\t%d\n", pl.enabled ? 1 : 0, bits, pl.tint, pl.tint2, pl.twoTone ? 1 : 0);
        s += "group\t" + pl.folder + "\t" + pl.name + buf;
    }
    for (const Zombie& z : g_App.zombies)
    {
        snprintf(buf, sizeof(buf), "\t%d\t%d\t%d\t%u\t", z.speed, z.heavy ? 1 : 0, z.sv.enabled ? 1 : 0, z.tint);
        s += "zombie\t" + z.sv.name + buf + z.folder + (z.legacy ? "\told\n" : "\tfile\n");
    }
    return s;
}

static std::vector<std::string> SplitTabs(const std::string& line)
{
    std::vector<std::string> out;
    size_t pos = 0;
    for (;;)
    {
        const size_t t = line.find('\t', pos);
        out.push_back(line.substr(pos, t == std::string::npos ? std::string::npos : t - pos));
        if (t == std::string::npos) break;
        pos = t + 1;
    }
    return out;
}

// The state text, taken apart: what each row was like, by its place.
struct WsState
{
    struct Group { bool enabled = true; int bits = 3; unsigned tint = 0, tint2 = 0; bool twoTone = false; int order = 0; };
    struct Zomb  { int speed = 2; bool heavy = false, enabled = true; unsigned tint = 0; int order = 0; };
    std::unordered_map<std::string, Group> groups;       // by DiskKey(folder, group name)
    std::unordered_map<std::string, Zomb>  zombies;      // by DiskKey of the file
    std::unordered_map<std::string, bool>  folders;      // lower path -> folded
};

static WsState ParseWsState(const std::string& text)
{
    WsState st;
    size_t pos = 0;
    int order = 0;
    while (pos < text.size())
    {
        size_t nl = text.find('\n', pos);
        if (nl == std::string::npos) nl = text.size();
        const std::string line = text.substr(pos, nl - pos);
        pos = nl + 1;
        if (line.empty() || line[0] == '#') continue;
        const std::vector<std::string> f = SplitTabs(line);
        if (f[0] == "folder" && f.size() >= 3) st.folders[ToLower(f[1])] = (f[2] == "1");
        else if (f[0] == "group" && f.size() >= 8)
        {
            WsState::Group g;
            g.enabled = (f[3] == "1");
            g.bits    = atoi(f[4].c_str());
            g.tint    = (unsigned)strtoul(f[5].c_str(), NULL, 10);
            g.tint2   = (unsigned)strtoul(f[6].c_str(), NULL, 10);
            g.twoTone = (f[7] == "1");
            g.order   = order++;
            st.groups[DiskKey(f[1], f[2])] = g;
        }
        else if (f[0] == "zombie" && f.size() >= 6)
        {
            WsState::Zomb z;
            z.speed   = ImClamp(atoi(f[2].c_str()), 1, 8);
            z.heavy   = (f[3] == "1");
            z.enabled = (f[4] == "1");
            z.tint    = (unsigned)strtoul(f[5].c_str(), NULL, 10);
            z.order   = order++;
            // written before 1.01 it says no folder: the old zombies directory
            const bool legacy = f.size() < 8 || f[7] == "old";
            st.zombies[DiskKey(f.size() > 6 ? f[6] : std::string(), f[1], legacy)] = z;
        }
    }
    return st;
}

// Which of the files are zombies: what the state says; for a file it does not
// know, a name that starts with "zom".
static void MarkZombies(std::vector<DiskEntry>& entries, const WsState& st)
{
    for (DiskEntry& e : entries)
    {
        if (e.legacy) continue;
        if (st.zombies.count(DiskKey(e.folder, e.stem))) { e.zombie = true; continue; }
        std::string base; int index = 0;
        SplitIndexedStem(e.stem, base, index);
        e.zombie = !st.groups.count(DiskKey(e.folder, base)) && ToLower(e.stem).compare(0, 3, "zom") == 0;
    }
}

static void LayGroupState(Player& pl, const WsState::Group& g)
{
    for (int k = 0; k < kSlotCount; k++)
        if (pl.slots[k].present) pl.slots[k].enabled = (g.bits >> k) & 1;
    pl.enabled = g.enabled;
    pl.tint    = g.tint;
    pl.tint2   = g.tint2;
    pl.twoTone = g.twoTone;
}

static void LayZombieState(Zombie& z, const WsState::Zomb& s)
{
    z.speed      = s.speed;
    z.heavy      = s.heavy;
    z.sv.enabled = s.enabled;
    z.tint       = s.tint;
}

static void WriteWsStateNow()
{
    if (!HasWorkspace() || !DirExists(WsRoot())) return;
    const std::string text = WsStateText();
    if (text == g_WsStateWritten) return;
    const std::string dir = JoinPath(WsRoot(), kStateDir);
    if (!DirExists(dir))
    {
        if (!EnsureDir(dir)) return;
        SetFileAttributesA(dir.c_str(), FILE_ATTRIBUTE_HIDDEN);
    }
    if (WriteTextFile(WsStatePath(), text)) g_WsStateWritten = text;
}

// Twice a second: whatever changed (an active switch, a colour, a folded
// folder) is written out.
static void WsStateTick()
{
    const double now = ImGui::GetTime();
    if (now < g_WsStateCheckAt) return;
    g_WsStateCheckAt = now + 0.5;
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) return;   // mid-drag on a colour wheel
    WriteWsStateNow();
}

// -----------------------------------------------------------------------------
// Watching the folder
// -----------------------------------------------------------------------------
static HANDLE g_WsWatch = INVALID_HANDLE_VALUE;
static double g_WsRescanAt = -1.0;

static void StopWatch()
{
    RecycleWait();
    if (g_WsWatch != INVALID_HANDLE_VALUE) FindCloseChangeNotification(g_WsWatch);
    g_WsWatch = INVALID_HANDLE_VALUE;
    g_WsRescanAt = -1.0;
}

static void StartWatch()
{
    StopWatch();
    if (!HasWorkspace()) return;
    g_WsWatch = FindFirstChangeNotificationA(WsRoot().c_str(), TRUE,
        FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE);
}

// -----------------------------------------------------------------------------
// Loose files at the root
// -----------------------------------------------------------------------------
static bool LooksLikeWarriorFile(const std::string& p)
{
    const std::string ext = ExtOf(FileNameOf(p));
    if (ext == ".asm") return true;
    if (!ext.empty()) return false;
    const long long n = FileSizeOf(p);
    return n > 0 && n <= 512;
}

// Only a directory that holds warriors and nothing else is taken for a folder
// of survivors: one stray document, or a directory inside it, and it is
// somebody's own folder -- not read as warriors, and never sorted.
static bool LooksLikeSurvivorFolder(const std::string& dir)
{
    const std::vector<std::string> inside = ListDirFiles(dir);
    if (inside.empty() || !ListSubDirs(dir).empty()) return false;
    for (const std::string& p : inside)
        if (!LooksLikeWarriorFile(p)) return false;
    return true;
}

static int LooseWarriorCount(const std::string& root)
{
    int n = 0;
    for (const std::string& p : ListDirFiles(root)) if (LooksLikeWarriorFile(p)) n++;
    for (const std::string& sub : ListSubDirs(root))
        if (!IsLayoutDirName(sub) && !CleanFolderName(sub).empty() && LooksLikeSurvivorFolder(JoinPath(root, sub)))
            n += (int)ListDirFiles(JoinPath(root, sub)).size();
    return n;
}

// Moves a flat pile into assembly and survivors. ".asm" is source; a small file
// without an extension is machine code. A directory of nothing but warriors is
// sorted the same way into a folder of the same name.
static int SortFolderIntoSubfolders(const std::string& root)
{
    int moved = 0;
    auto sortDir = [&](const std::string& from, const std::string& sub) {
        for (const std::string& p : ListDirFiles(from))
        {
            if (!LooksLikeWarriorFile(p)) continue;
            const std::string fn  = FileNameOf(p);
            const std::string ext = ExtOf(fn);
            std::string to = JoinPath(root, (ext == ".asm") ? kAsmDir : kSurvDir);
            if (!sub.empty()) to = JoinPath(to, sub);
            if (!MakeDirs(to)) continue;
            if (!MoveFileA(p.c_str(), JoinPath(to, fn).c_str())) continue;
            RecMove(p, JoinPath(to, fn));
            moved++;
        }
    };
    sortDir(root, std::string());
    for (const std::string& sub : ListSubDirs(root))
    {
        if (IsLayoutDirName(sub) || CleanFolderName(sub).empty()) continue;
        if (!LooksLikeSurvivorFolder(JoinPath(root, sub))) continue;
        sortDir(JoinPath(root, sub), sub);
        if (RemoveDirectoryA(JoinPath(root, sub).c_str())) RecRemovedDir(JoinPath(root, sub));   // only if the sort emptied it
    }
    return moved;
}

static int g_WsLooseFiles = 0;            // warriors lying at the root of an open workspace

// -----------------------------------------------------------------------------
// Opening, closing, reloading
// -----------------------------------------------------------------------------
static std::string g_SortPromptRoot;      // non-empty while the sort popup is up

static void AddRecentWorkspace(const std::string& root)
{
    std::vector<std::string>& r = g_App.recentWorkspaces;
    for (size_t i = 0; i < r.size(); i++)
        if (ToLower(r[i]) == ToLower(root)) { r.erase(r.begin() + i); break; }
    r.insert(r.begin(), root);
    if (r.size() > 8) r.resize(8);
}

static std::string FullPathOf(const std::string& p)
{
    char buf[MAX_PATH * 2] = "";
    const DWORD n = GetFullPathNameA(p.c_str(), sizeof(buf), buf, NULL);
    std::string out = (n > 0 && n < sizeof(buf)) ? std::string(buf) : p;
    while (out.size() > 3 && (out.back() == '\\' || out.back() == '/')) out.pop_back();
    return out;
}

static void SelectFirstRow()
{
    const std::vector<Ref> rows = FlatRows();
    for (const Ref& r : rows)
    {
        if (IsFolderRef(r) || r.slot != -1) continue;
        Ref t = r;
        t.slot = g_App.players[r.player].FirstLoaded();
        if (t.slot < 0) continue;
        g_App.selection.assign(1, r);
        g_App.anchor = r;
        OpenInEditor(t);
        return;
    }
}

// Reads the whole workspace into the lists, replacing what was there.
static void LoadWorkspaceContents()
{
    { PERF("o.clear"); ClearWorkspace(); }
    std::vector<std::string> folders;
    std::vector<DiskEntry> entries;
    { PERF("o.scan"); ScanTree(std::string(), folders, entries, 0); ScanZombies(entries); }
    g_WsStateWritten.clear();
    ReadTextFile(WsStatePath(), g_WsStateWritten);
    const WsState st = ParseWsState(g_WsStateWritten);
    MarkZombies(entries, st);
    // folders load shut, however they were left
    { PERF("o.folders"); for (const std::string& f : folders) { const int fi = EnsureFolder(f); g_App.folders[fi].collapsed = true; } }
    { PERF("o.place"); PlaceDiskEntries(entries, true); }
    // Groups the state does not know (new ones, or a workspace opened for the
    // first time) stay active with their own colour.
    for (Player& pl : g_App.players)
    {
        auto it = st.groups.find(DiskKey(pl.folder, pl.name));
        if (it != st.groups.end()) LayGroupState(pl, it->second);
    }
    for (Zombie& z : g_App.zombies)
    {
        auto it = st.zombies.find(DiskKey(z.folder, z.sv.name, z.legacy));
        if (it != st.zombies.end()) LayZombieState(z, it->second);
    }
    SortFolders();
    { PERF("o.loose"); g_WsLooseFiles = LooseWarriorCount(WsRoot()); }
}

// Saves what is unsaved and lets go of the folder.
static void CloseWorkspace()
{
    if (!HasWorkspace()) return;
    FlushEditorToModel();
    SaveDirty();
    WriteWsStateNow();
    StopWatch();
    ClearWorkspace();
    g_WsStateWritten.clear();
    g_Undo.clear();
    g_Redo.clear();
    g_App.lastFolder.clear();
    g_WsLooseFiles = 0;
    g_App.status = "Workspace closed";
}

static void OpenWorkspace(const std::string& rootIn)
{
    if (rootIn.empty()) return;
    const std::string root = FullPathOf(rootIn);
    if (!DirExists(root)) { g_App.status = "No such folder: " + root; return; }

    // Warriors lying loose in a folder with no layout yet: nothing is moved
    // without asking.
    const bool structured = DirExists(JoinPath(root, kAsmDir)) || DirExists(JoinPath(root, kSurvDir)) ||
                            DirExists(JoinPath(root, kZombDir));
    if (!structured && LooseWarriorCount(root) > 0)
    {
        if (g_App.folderSortMode == 1) SortFolderIntoSubfolders(root);
        else { g_SortPromptRoot = root; return; }
    }

    { PERF("o.close"); CloseWorkspace(); }
    g_App.lastFolder = root;
    AddRecentWorkspace(root);
    LoadWorkspaceContents();
    { PERF("o.watch"); StartWatch(); }
    { PERF("o.select"); SelectFirstRow(); }

    int active = 0;
    for (const Player& pl : g_App.players) if (pl.enabled) active++;
    char buf[256];
    snprintf(buf, sizeof(buf), "%s: %d group(s), %d active, %d folder(s), %d zombie(s)",
             FileNameOf(root).c_str(), (int)g_App.players.size(), active,
             (int)g_App.folders.size(), (int)g_App.zombies.size());
    g_App.status = buf;
}

static void PickWorkspace()
{
    const std::string start = HasWorkspace() ? ParentDir(WsRoot()) : std::string();
    const std::string dir = BrowseForFolder(g_Hwnd, "Open a workspace folder (or make a new one)", start);
    if (!dir.empty()) OpenWorkspace(dir);
}

static void RevealInExplorer(const std::string& path)
{
    if (path.empty()) return;
    if (DirExists(path)) ShellExecuteA(g_Hwnd, "open", path.c_str(), NULL, NULL, SW_SHOWNORMAL);
    else
    {
        const std::string args = "/select,\"" + path + "\"";
        ShellExecuteA(g_Hwnd, "open", "explorer.exe", args.c_str(), NULL, SW_SHOWNORMAL);
    }
}

// Brings the lists in line with the disk after something changed it outside
// the app: new files come in, files that are gone take their survivors with
// them (unless there are edits in hand, which recreate the file), and a file
// that was edited elsewhere is read again. Rows that come in are laid out as
// `lay` says (their colour, whether they are zombies); without one, as the state
// file last had them. `freshOut` gets the rows that came in.
static void ReconcileWorkspace(const WsState* lay = nullptr, std::vector<RefKey>* freshOut = nullptr)
{
    if (!HasWorkspace()) return;
    if (!DirExists(WsRoot())) { g_App.status = "The workspace folder is gone: " + WsRoot(); return; }
    RecycleWait();
    FlushEditorToModel();
    const SelectionMemo memo = RememberSelection();
    const Survivor* openBefore = SurvivorAt(g_App.open);

    std::vector<std::string> folders;
    std::vector<DiskEntry> entries;
    ScanTree(std::string(), folders, entries, 0);
    ScanZombies(entries);
    WsState own;
    if (!lay) { own = ParseWsState(g_WsStateWritten); lay = &own; }
    std::map<std::string, const DiskEntry*> disk;
    for (const DiskEntry& e : entries) disk[DiskKey(e.folder, e.stem, e.legacy)] = &e;
    std::set<std::string> matched;

    int added = 0, gone = 0, reread = 0;
    for (int p = (int)g_App.players.size() - 1; p >= 0; p--)
    {
        Player& pl = g_App.players[p];
        for (int k = 0; k < kSlotCount; k++)
        {
            Survivor& sv = pl.slots[k];
            if (!sv.present) continue;
            const std::string key = DiskKey(pl.folder, sv.name);
            auto it = disk.find(key);
            if (it == disk.end())
            {
                if (!sv.dirty) { const bool en = sv.enabled; sv = Survivor(); sv.enabled = en; gone++; }
                continue;
            }
            matched.insert(key);
            const DiskEntry& e = *it->second;
            if (sv.dirty) continue;                       // edits in hand win
            const bool asmMoved = !e.asmPath.empty() && e.asmTime != sv.asmTime;
            const bool binMoved = e.asmPath.empty() && !e.binPath.empty() && e.binTime != sv.binTime;
            if (asmMoved || binMoved)
            {
                LoadSurvivorFromDisk(sv, e, AsmPathFor(pl.folder, sv.name), BinPathFor(pl.folder, sv.name), false);
                RefreshEditorIfOpen(&sv);
                reread++;
            }
            else
            {
                sv.asmTime = e.asmTime ? e.asmTime : sv.asmTime;
                if (!e.binPath.empty()) sv.binTime = e.binTime;
            }
        }
        if (pl.LoadedCount() == 0) { g_App.players.erase(g_App.players.begin() + p); MarkPlayersChanged(); }
    }

    for (int zi = (int)g_App.zombies.size() - 1; zi >= 0; zi--)
    {
        Zombie& z = g_App.zombies[zi];
        const std::string key = DiskKey(z.folder, z.sv.name, z.legacy);
        auto it = disk.find(key);
        if (it == disk.end())
        {
            if (!z.sv.dirty) { g_App.zombies.erase(g_App.zombies.begin() + zi); MarkPlayersChanged(); gone++; }
            continue;
        }
        matched.insert(key);
        const DiskEntry& e = *it->second;
        if (z.sv.dirty) continue;
        if ((!e.asmPath.empty() && e.asmTime != z.sv.asmTime) ||
            (e.asmPath.empty() && !e.binPath.empty() && e.binTime != z.sv.binTime))
        {
            LoadSurvivorFromDisk(z.sv, e, ZombieAsmPath(z.folder, e.stem, z.legacy), ZombieBinPath(z.folder, e.stem, z.legacy), false);
            RefreshEditorIfOpen(&z.sv);
            reread++;
        }
    }

    std::vector<DiskEntry> fresh;
    for (const DiskEntry& e : entries)
        if (!matched.count(DiskKey(e.folder, e.stem, e.legacy))) fresh.push_back(e);
    MarkZombies(fresh, *lay);
    std::vector<std::string> newFolders;
    for (const std::string& f : folders)
        if (FolderIndex(f) < 0)
        {
            const int fi = EnsureFolder(f);
            auto it = lay->folders.find(ToLower(f));
            g_App.folders[fi].collapsed = it == lay->folders.end() || it->second;
            newFolders.push_back(f);
            added++;
        }
    std::set<std::string> hadGroup;
    for (const DiskEntry& e : fresh)
    {
        if (e.zombie) continue;
        std::string base; int index = 0;
        SplitIndexedStem(e.stem, base, index);
        const std::string gk = DiskKey(e.folder, base);
        for (int p : PlayersInFolder(e.folder)) if (ToLower(g_App.players[p].name) == ToLower(base)) hadGroup.insert(gk);
    }
    { PERF("r.place"); PlaceDiskEntries(fresh, true); }
    added += (int)fresh.size();
    // where each row is now (a scan per file that came in was quadratic)
    std::unordered_map<std::string, int> groupAt, zombieAt;
    if (!fresh.empty())
    {
        for (int i = 0; i < (int)g_App.players.size(); i++) groupAt.emplace(DiskKey(g_App.players[i].folder, g_App.players[i].name), i);
        for (int i = 0; i < (int)g_App.zombies.size(); i++)
            zombieAt.emplace(DiskKey(g_App.zombies[i].folder, g_App.zombies[i].sv.name, g_App.zombies[i].legacy), i);
    }
    std::set<std::string> laid;
    for (const DiskEntry& e : fresh)
    {
        RefKey k;
        k.folder = e.folder;
        if (e.zombie)
        {
            k.kind = 1; k.name = e.stem; k.slot = e.legacy ? 1 : 0;
            const std::string zk = DiskKey(e.folder, e.stem, e.legacy);
            auto at = zombieAt.find(zk);
            auto it = lay->zombies.find(zk);
            if (at != zombieAt.end() && it != lay->zombies.end()) LayZombieState(g_App.zombies[at->second], it->second);
        }
        else
        {
            int index = 0;
            SplitIndexedStem(e.stem, k.name, index);
            k.kind = 0; k.slot = -1;
            const std::string gk = DiskKey(e.folder, k.name);
            auto at = groupAt.find(gk);
            Player* pl = at == groupAt.end() ? NULL : &g_App.players[at->second];
            auto it = lay->groups.find(gk);
            const bool slotOk = index >= 1 && index <= kSlotCount;
            if (hadGroup.count(gk))
            {
                // one of a group's two survivors came back
                if (slotOk) k.slot = index - 1;
                if (pl && it != lay->groups.end() && slotOk)
                    pl->slots[index - 1].enabled = (it->second.bits >> (index - 1)) & 1;
            }
            else
            {
                if (!laid.insert(gk).second) continue;
                if (pl && it != lay->groups.end()) LayGroupState(*pl, it->second);
            }
        }
        if (freshOut && std::find_if(newFolders.begin(), newFolders.end(), [&](const std::string& f) { return FolderUnder(k.folder, f); }) == newFolders.end())
            freshOut->push_back(k);
    }
    if (freshOut)
        for (const std::string& f : newFolders)
        {
            bool inside = false;
            for (const std::string& g : newFolders) if (ToLower(g) == ToLower(FolderParent(f))) inside = true;
            if (!inside) { RefKey k; k.kind = 2; k.folder = f; freshOut->push_back(k); }
        }

    // folders whose directories are gone, with nothing left in them
    for (int fi = (int)g_App.folders.size() - 1; fi >= 0; fi--)
    {
        const std::string& path = g_App.folders[fi].path;
        if (DirExists(TreeDir(kSurvDir, path)) || DirExists(TreeDir(kAsmDir, path))) continue;
        if (!GroupsUnder(path).empty() || !ZombiesUnder(path).empty()) continue;
        bool child = false;
        for (const GroupFolder& g : g_App.folders)
            if (ToLower(FolderParent(g.path)) == ToLower(path)) child = true;
        if (child) continue;
        g_App.folders.erase(g_App.folders.begin() + fi);
        MarkFoldersChanged();
        gone++;
    }

    SortFolders();
    g_WsLooseFiles = LooseWarriorCount(WsRoot());
    if (added || gone)
    {
        RestoreSelection(memo);
        if (SurvivorAt(g_App.open) != openBefore && g_App.open.Valid()) RefreshEditorIfOpen(SurvivorAt(g_App.open));
    }
    if (added || gone || reread)
    {
        std::string s = "Workspace changed on disk:";
        if (added)  s += " " + std::to_string(added) + " new";
        if (gone)   s += std::string(added ? "," : "") + " " + std::to_string(gone) + " gone";
        if (reread) s += std::string(added || gone ? "," : "") + " " + std::to_string(reread) + " re-read";
        g_App.status = s;
    }
}

// Once a frame: has anything under the folder changed? Changes come in bursts
// (and include our own saves), so the rescan waits for a quiet moment.
static void WsWatchTick()
{
    if (g_WsWatch == INVALID_HANDLE_VALUE) return;
    const double now = ImGui::GetTime();
    if (WaitForSingleObject(g_WsWatch, 0) == WAIT_OBJECT_0)
    {
        FindNextChangeNotification(g_WsWatch);
        g_WsRescanAt = now + 0.35;
    }
    if (g_RecycleFailed.exchange(false))
    {
        g_App.status = "Some files could not be deleted (in use, or protected) -- they stay in the workspace";
        g_WsRescanAt = now + 0.35;
    }
    // a deletion still on its way to the Recycle Bin is not a disk to read yet
    if (g_RecycleBusy.load()) { if (g_WsRescanAt > 0.0) g_WsRescanAt = ImMax(g_WsRescanAt, now + 0.2); return; }
    if (!g_RecycleBusy.load() && g_RecycleThread.joinable()) g_RecycleThread.join();
    if (g_WsRescanAt > 0.0 && now >= g_WsRescanAt &&
        !ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsAnyItemActive() && !ImGui::IsDragDropActive())
    {
        g_WsRescanAt = -1.0;
        ReconcileWorkspace();
    }
}

// -----------------------------------------------------------------------------
// Making things
// -----------------------------------------------------------------------------
// Group names (lower case) already used in a folder -- in the lists, and by any
// file on disk the lists do not have yet.
static std::set<std::string> TakenGroupNames(const std::string& folder)
{
    std::set<std::string> s;
    for (int p : PlayersInFolder(folder)) s.insert(ToLower(g_App.players[p].name));
    for (const char* kind : { kSurvDir, kAsmDir })
        for (const std::string& p : ListDirFiles(TreeDir(kind, folder)))
        {
            std::string base; int index = 0;
            SplitIndexedStem(StemOf(FileNameOf(p)), base, index);
            s.insert(ToLower(base));
        }
    return s;
}

// File stems (lower case) already used in a folder, by anything.
static std::set<std::string> TakenStems(const std::string& folder)
{
    std::set<std::string> s;
    for (const Zombie& z : g_App.zombies) if (ToLower(z.folder) == ToLower(folder)) s.insert(ToLower(z.sv.name));
    for (const char* kind : { kSurvDir, kAsmDir })
        for (const std::string& p : ListDirFiles(TreeDir(kind, folder))) s.insert(ToLower(StemOf(FileNameOf(p))));
    if (folder.empty()) for (const std::string& p : ListDirFiles(ZombieDir())) s.insert(ToLower(StemOf(FileNameOf(p))));
    return s;
}

static std::string UniqueName(const std::string& want, const std::set<std::string>& taken, const char* sep)
{
    if (!taken.count(ToLower(want))) return want;
    for (int n = 2; n < 1000; n++)
    {
        const std::string c = want + sep + std::to_string(n);
        if (!taken.count(ToLower(c))) return c;
    }
    return want + sep + "x";
}

// The folder new things go into: the selected folder, or the folder of the
// selected group, or the top.
static std::string TargetFolder()
{
    const Ref r = g_App.anchor.Valid() ? g_App.anchor
                : (g_App.selection.empty() ? Ref() : g_App.selection.back());
    if (IsFolderRef(r) && r.slot < (int)g_App.folders.size()) return g_App.folders[r.slot].path;
    if (IsZombieRef(r) && r.slot < (int)g_App.zombies.size()) return g_App.zombies[r.slot].folder;
    if (r.player >= 0 && r.player < (int)g_App.players.size()) return g_App.players[r.player].folder;
    return FolderIndex(g_LastFolder) >= 0 ? g_LastFolder : std::string();
}

static void NewFolderIn(const std::string& parent)
{
    if (!HasWorkspace()) { g_App.status = "Open a workspace first"; return; }
    std::set<std::string> taken;
    for (const GroupFolder& f : g_App.folders)
        if (ToLower(FolderParent(f.path)) == ToLower(parent)) taken.insert(ToLower(FolderLeaf(f.path)));
    for (const char* kind : { kSurvDir, kAsmDir })
        for (const std::string& d : ListSubDirs(TreeDir(kind, parent))) taken.insert(ToLower(d));
    const std::string path = FolderJoin(parent, UniqueName("New folder", taken, " "));
    if (!MakeDirs(TreeDir(kSurvDir, path)) || !MakeDirs(TreeDir(kAsmDir, path)))
    {
        g_App.status = "Could not create " + TreeDir(kSurvDir, path);
        return;
    }
    const int fi = EnsureFolder(path);
    (void)fi;
    SortFolders();
    RevealFolder(parent);
    Ref r; r.player = kFolderPlayer; r.slot = FolderIndex(path);
    g_App.selection.assign(1, r);
    g_App.anchor = r;
    BeginInlineRename(r);
    g_GroupsFocus = true;
    g_App.status = "Created " + path + " -- type a name, Enter keeps it";
}

static void NewGroupIn(const std::string& folder)
{
    if (!HasWorkspace()) { g_App.status = "Open a workspace first"; return; }
    if (!folder.empty() && FolderIndex(folder) < 0) EnsureFolder(folder);
    MakeDirs(TreeDir(kSurvDir, folder));
    MakeDirs(TreeDir(kAsmDir, folder));
    const std::set<std::string> taken = TakenGroupNames(folder);
    std::string name;
    for (int i = 0; i < 26 && name.empty(); i++)
    {
        const std::string c = std::string("Group ") + (char)('A' + i);
        if (!taken.count(ToLower(c))) name = c;
    }
    if (name.empty()) name = UniqueName("Group", taken, " ");

    FlushEditorToModel();
    const int pi = FindOrCreatePlayer(name, folder);
    g_App.players[pi].tint  = NextPaletteTint();      // made here: the palette in turn
    g_App.players[pi].tint2 = SlotTint(g_App.players[pi].tint, 1);
    bool ok = true;
    for (int s = 0; s < kSlotCount; s++)
    {
        Survivor& sv = g_App.players[pi].slots[s];
        sv.name    = SurvivorStem(name, s);
        sv.asmPath = AsmPathFor(folder, sv.name);
        sv.binPath = BinPathFor(folder, sv.name);
        sv.code    = kTemplate;
        sv.present = true;
        sv.enabled = true;
        ReassembleSurvivor(sv);
        ok = WriteSurvivorFiles(sv) && ok;
        RecCreated(sv.asmPath);
        RecCreated(sv.binPath);
    }
    RevealFolder(folder);
    Ref r; r.player = pi; r.slot = -1;
    g_App.selection.assign(1, r);
    g_App.anchor = r;
    Ref open = r; open.slot = 0;
    OpenInEditor(open);
    BeginInlineRename(r);
    g_GroupsFocus = true;
    g_App.status = ok ? "Created " + name + " -- type a name, Enter keeps it"
                      : "Created " + name + ", but could not write its files";
}

static void NewZombieIn(const std::string& folder)
{
    if (!HasWorkspace()) { g_App.status = "Open a workspace first"; return; }
    if (!folder.empty() && FolderIndex(folder) < 0) EnsureFolder(folder);
    MakeDirs(TreeDir(kSurvDir, folder));
    MakeDirs(TreeDir(kAsmDir, folder));
    const std::string stem = UniqueName("zombie", TakenStems(folder), " ");
    Zombie z;
    z.name   = stem;
    z.folder = folder;
    z.tint   = kPlayerTints[(g_App.zombies.size() + 3) % (sizeof(kPlayerTints) / sizeof(kPlayerTints[0]))];
    z.speed  = g_App.zombieSpeed;
    z.sv.name    = stem;
    z.sv.asmPath = AsmPathFor(folder, stem);
    z.sv.binPath = BinPathFor(folder, stem);
    z.sv.code    = kTemplate;
    z.sv.present = true;
    ReassembleSurvivor(z.sv);
    const bool ok = WriteSurvivorFiles(z.sv);
    RecCreated(z.sv.asmPath);
    RecCreated(z.sv.binPath);
    FlushEditorToModel();
    g_App.zombies.push_back(std::move(z));
    MarkPlayersChanged();

    RevealFolder(folder);
    Ref r; r.player = kZombiePlayer; r.slot = (int)g_App.zombies.size() - 1;
    g_App.selection.assign(1, r);
    g_App.anchor = r;
    OpenInEditor(r);
    BeginInlineRename(r);
    g_GroupsFocus = true;
    g_App.status = ok ? "Created " + stem + " -- type a name, Enter keeps it"
                      : "Created " + stem + ", but could not write its files";
}

// -----------------------------------------------------------------------------
// Renaming and moving
// -----------------------------------------------------------------------------
// All or nothing: if one move fails, the ones already done are put back.
static bool DoMoves(const std::vector<FileMove>& moves, std::string& err)
{
    for (const FileMove& m : moves)
        if (ToLower(m.from) != ToLower(m.to) && PathExists(m.to))
        { err = FileNameOf(m.to) + " is already there"; return false; }
    std::vector<FileMove> done;
    for (const FileMove& m : moves)
    {
        if (m.from == m.to) continue;
        MakeDirs(ParentDir(m.to));
        if (!MoveFileA(m.from.c_str(), m.to.c_str()))
        {
            err = "could not move " + FileNameOf(m.from);
            for (size_t i = done.size(); i-- > 0; ) MoveFileA(done[i].to.c_str(), done[i].from.c_str());
            return false;
        }
        done.push_back(m);
    }
    for (const FileMove& m : done) RecMove(m.from, m.to);
    return true;
}

static bool RenameGroup(int pi, const std::string& raw)
{
    if (pi < 0 || pi >= (int)g_App.players.size()) return false;
    Player& pl = g_App.players[pi];
    const std::string name = CleanGroupName(raw);
    if (name.empty()) { g_App.status = "\"" + raw + "\" can't be a group name"; return false; }
    if (name == pl.name) return true;
    for (int q = 0; q < (int)g_App.players.size(); q++)
        if (q != pi && ToLower(g_App.players[q].name) == ToLower(name) &&
            ToLower(g_App.players[q].folder) == ToLower(pl.folder))
        {
            g_App.status = (pl.folder.empty() ? std::string("There is already a group") : pl.folder + " already has a group")
                         + " called " + name;
            return false;
        }

    FlushEditorToModel();
    std::vector<FileMove> moves;
    for (int k = 0; k < kSlotCount; k++)
    {
        const Survivor& sv = pl.slots[k];
        if (!sv.present) continue;
        const std::string stem = SurvivorStem(name, k);
        if (PathExists(sv.asmPath)) moves.push_back({ sv.asmPath, AsmPathFor(pl.folder, stem) });
        if (PathExists(sv.binPath)) moves.push_back({ sv.binPath, BinPathFor(pl.folder, stem) });
    }
    std::string err;
    if (!DoMoves(moves, err)) { g_App.status = "Could not rename " + pl.name + ": " + err; return false; }
    for (int k = 0; k < kSlotCount; k++)
    {
        Survivor& sv = pl.slots[k];
        if (!sv.present) continue;
        sv.name    = SurvivorStem(name, k);
        sv.asmPath = AsmPathFor(pl.folder, sv.name);
        sv.binPath = BinPathFor(pl.folder, sv.name);
    }
    g_App.status = "Renamed " + pl.name + " to " + name;
    pl.name = name;
    MarkPlayersChanged();
    return true;
}

static bool RenameZombie(int zi, const std::string& raw)
{
    if (zi < 0 || zi >= (int)g_App.zombies.size()) return false;
    Zombie& z = g_App.zombies[zi];
    const std::string stem = CleanFileName(raw);
    if (stem.empty() || stem.find('.') != std::string::npos)
    { g_App.status = "\"" + raw + "\" can't be a zombie's file name"; return false; }
    if (stem == z.sv.name) return true;
    std::set<std::string> taken = TakenStems(z.folder);
    taken.erase(ToLower(z.sv.name));
    if (taken.count(ToLower(stem))) { g_App.status = "There is already a file called " + stem + " here"; return false; }

    FlushEditorToModel();
    std::vector<FileMove> moves;
    const std::string na = ZombieAsmPath(z.folder, stem, z.legacy), nb = ZombieBinPath(z.folder, stem, z.legacy);
    if (PathExists(z.sv.asmPath)) moves.push_back({ z.sv.asmPath, na });
    if (PathExists(z.sv.binPath)) moves.push_back({ z.sv.binPath, nb });
    std::string err;
    if (!DoMoves(moves, err)) { g_App.status = "Could not rename " + z.name + ": " + err; return false; }
    z.sv.asmPath = na;
    z.sv.binPath = nb;
    z.sv.name = stem;
    g_App.status = "Renamed " + z.name + " to " + stem;
    z.name = stem;
    return true;
}

// Moves (or renames: same thing) a folder and everything under it.
static bool MoveFolderTo(const std::string& oldPath, const std::string& newPath)
{
    if (oldPath.empty() || newPath.empty() || oldPath == newPath) return true;
    const bool caseOnly = ToLower(oldPath) == ToLower(newPath);
    if (!caseOnly && FolderUnder(newPath, oldPath))
    { g_App.status = "A folder can't go inside itself"; return false; }
    if (!caseOnly && (FolderIndex(newPath) >= 0 || DirExists(TreeDir(kSurvDir, newPath)) ||
                      DirExists(TreeDir(kAsmDir, newPath))))
    { g_App.status = newPath + " already exists"; return false; }

    FlushEditorToModel();
    SelectionMemo memo = RememberSelection();
    std::vector<FileMove> moves;
    for (const char* kind : { kSurvDir, kAsmDir })
        if (DirExists(TreeDir(kind, oldPath))) moves.push_back({ TreeDir(kind, oldPath), TreeDir(kind, newPath) });
    std::string err;
    if (!DoMoves(moves, err)) { g_App.status = "Could not move " + oldPath + ": " + err; return false; }
    // both trees keep the same shape
    MakeDirs(TreeDir(kSurvDir, newPath));
    MakeDirs(TreeDir(kAsmDir, newPath));

    auto rebase = [&](std::string& p) {
        if (!p.empty() && FolderUnder(p, oldPath)) p = newPath + p.substr(oldPath.size());
    };
    for (GroupFolder& f : g_App.folders) rebase(f.path);
    for (Player& pl : g_App.players)
    {
        if (!FolderUnder(pl.folder, oldPath)) continue;
        rebase(pl.folder);
        for (Survivor& sv : pl.slots)
        {
            if (!sv.present) continue;
            sv.asmPath = AsmPathFor(pl.folder, sv.name);
            sv.binPath = BinPathFor(pl.folder, sv.name);
        }
    }
    for (Zombie& z : g_App.zombies)
    {
        if (z.legacy || !FolderUnder(z.folder, oldPath)) continue;
        rebase(z.folder);
        z.sv.asmPath = AsmPathFor(z.folder, z.sv.name);
        z.sv.binPath = BinPathFor(z.folder, z.sv.name);
    }
    for (RefKey& k : memo.sel) rebase(k.folder);
    if (memo.anchor.kind >= 0) rebase(memo.anchor.folder);
    if (memo.open.kind >= 0) rebase(memo.open.folder);
    SortFolders();
    RestoreSelection(memo);
    RevealFolder(FolderParent(newPath));
    return true;
}

static bool RenameFolder(const std::string& path, const std::string& raw)
{
    const std::string leaf = CleanFolderName(raw);
    if (leaf.empty()) { g_App.status = "\"" + raw + "\" can't be a folder name"; return false; }
    const std::string to = FolderJoin(FolderParent(path), leaf);
    if (!MoveFolderTo(path, to)) return false;
    if (to != path) g_App.status = "Renamed " + FolderLeaf(path) + " to " + leaf;
    return true;
}

// Moves whatever these rows are -- groups, single survivors, zombies, folders
// with everything in them -- into a folder ("" is the top).
static void MoveItemsTo(const std::vector<RefKey>& items, const std::string& folderRaw)
{
    if (!HasWorkspace()) return;
    std::string folder = folderRaw;
    if (!folder.empty())
    {
        const int fi = FolderIndex(folder);
        folder = fi >= 0 ? g_App.folders[fi].path : folder;     // an existing folder keeps its spelling
        EnsureFolder(folder);
        MakeDirs(TreeDir(kSurvDir, folder));
        MakeDirs(TreeDir(kAsmDir, folder));
    }
    FlushEditorToModel();
    SelectionMemo memo = RememberSelection();
    const std::string where = folder.empty() ? std::string("the top") : FolderLeaf(folder);
    int groups = 0, singles = 0, zombies = 0, folders = 0;
    std::string firstErr;
    auto refuse = [&firstErr](const std::string& why) { if (firstErr.empty()) firstErr = why; };
    // the selection follows what moved
    auto follow = [&memo](const RefKey& from, const RefKey& to) {
        auto same = [&](const RefKey& k) {
            return k.kind == from.kind && ToLower(k.folder) == ToLower(from.folder) && ToLower(k.name) == ToLower(from.name) &&
                   (from.slot == -1 || k.slot == from.slot);
        };
        auto one = [&](RefKey& k) { if (same(k)) { k.folder = to.folder; if (k.kind == 1) k.slot = to.slot; } };
        for (RefKey& k : memo.sel) one(k);
        one(memo.anchor);
        one(memo.open);
    };

    for (const RefKey& k : items)
    {
        const Ref r = RefOfKey(k);
        if (!r.Valid()) continue;
        if (k.kind == 2)
        {
            // refs are worked out again after each folder: moving one reorders them
            if (ToLower(FolderParent(k.folder)) == ToLower(folder)) continue;
            RestoreSelection(memo);
            if (MoveFolderTo(k.folder, FolderJoin(folder, FolderLeaf(k.folder)))) folders++;
            else refuse(g_App.status);
            memo = RememberSelection();
        }
        else if (k.kind == 1)
        {
            Zombie& z = g_App.zombies[r.slot];
            if (ToLower(z.folder) == ToLower(folder)) continue;
            if (TakenStems(folder).count(ToLower(z.sv.name))) { refuse(where + " already has a file called " + z.sv.name); continue; }
            const std::string na = AsmPathFor(folder, z.sv.name), nb = BinPathFor(folder, z.sv.name);
            std::vector<FileMove> moves;
            if (PathExists(z.sv.asmPath)) moves.push_back({ z.sv.asmPath, na });
            if (PathExists(z.sv.binPath)) moves.push_back({ z.sv.binPath, nb });
            std::string why;
            if (!DoMoves(moves, why)) { refuse(why); continue; }
            z.folder = folder;
            z.legacy = false;
            z.sv.asmPath = na;
            z.sv.binPath = nb;
            MarkPlayersChanged();
            follow(k, KeyOfRef(r));
            zombies++;
        }
        else
        {
            Player& pl = g_App.players[r.player];
            if (ToLower(pl.folder) == ToLower(folder)) continue;
            const bool whole = k.slot < 0 || pl.LoadedCount() == 1;
            RefKey tk; tk.kind = 0; tk.folder = folder; tk.name = pl.name; tk.slot = -1;
            const Ref there = RefOfKey(tk);
            if (whole && k.slot < 0 && there.Valid())
            {
                refuse((folder.empty() ? std::string("there is already a loose group") : where + " already has a group") + " called " + pl.name);
                continue;
            }
            if (k.slot >= 0 && there.Valid() && g_App.players[there.player].slots[k.slot].present)
            { refuse(where + " already has a " + pl.slots[k.slot].name); continue; }
            std::vector<FileMove> moves;
            for (int s = 0; s < kSlotCount; s++)
            {
                const Survivor& sv = pl.slots[s];
                if (!sv.present || (k.slot >= 0 && s != k.slot)) continue;
                if (PathExists(sv.asmPath)) moves.push_back({ sv.asmPath, AsmPathFor(folder, sv.name) });
                if (PathExists(sv.binPath)) moves.push_back({ sv.binPath, BinPathFor(folder, sv.name) });
            }
            std::string why;
            if (!DoMoves(moves, why)) { refuse(why); continue; }
            auto rehome = [&folder](Survivor& sv) {
                sv.asmPath = AsmPathFor(folder, sv.name);
                sv.binPath = BinPathFor(folder, sv.name);
            };
            if (k.slot < 0)
            {
                pl.folder = folder;
                for (Survivor& sv : pl.slots) if (sv.present) rehome(sv);
                MarkPlayersChanged();
                follow(k, tk);
                groups++;
            }
            else
            {
                // one survivor: into the group of the same name there, or a new one
                const int from = r.player;
                const int to = FindOrCreatePlayer(pl.name, folder);     // (may move the list: pl is stale)
                Player& a = g_App.players[from];
                Player& b = g_App.players[to];
                if (!there.Valid())
                {
                    b.tint = a.tint; b.tint2 = a.tint2; b.twoTone = a.twoTone; b.enabled = a.enabled;
                }
                b.slots[k.slot] = std::move(a.slots[k.slot]);
                rehome(b.slots[k.slot]);
                a.slots[k.slot] = Survivor();
                a.slots[k.slot].enabled = false;
                if (a.LoadedCount() == 0) g_App.players.erase(g_App.players.begin() + from);
                MarkPlayersChanged();
                follow(k, tk);
                singles++;
            }
        }
    }
    RestoreSelection(memo);
    RevealFolder(folder);

    std::string what;
    auto part = [&what](int n, const char* one, const char* many) {
        if (n) what += (what.empty() ? "" : ", ") + std::to_string(n) + " " + (n == 1 ? one : many);
    };
    part(folders, "folder", "folders");
    part(groups, "group", "groups");
    part(singles, "survivor", "survivors");
    part(zombies, "zombie", "zombies");
    if (what.empty()) g_App.status = firstErr.empty() ? "Already there" : "Not moved: " + firstErr;
    else g_App.status = "Moved " + what + (folder.empty() ? " to the top" : " into " + folder) +
                        (firstErr.empty() ? std::string() : "  -- skipped some: " + firstErr);
}

// A folder's groups, zombies and folders go up one level, and the folder goes.
static void UngroupFolder(const std::string& path)
{
    const int fi = FolderIndex(path);
    if (fi < 0) return;
    const std::string parent = FolderParent(path);
    std::vector<RefKey> inside;
    for (int c : FolderChildren(path)) inside.push_back(FolderKey(c));
    for (int p : GroupsIn(path)) inside.push_back(GroupKey(p));
    for (int zi : ZombiesIn(path)) { Ref r; r.player = kZombiePlayer; r.slot = zi; inside.push_back(KeyOfRef(r)); }
    MoveItemsTo(inside, parent);
    if (!GroupsUnder(path).empty() || !ZombiesUnder(path).empty() || !FolderChildren(path).empty()) return;    // something would not move
    bool empty = true;
    for (const char* kind : { kSurvDir, kAsmDir })
        if (!ListDirFiles(TreeDir(kind, path)).empty() || !ListSubDirs(TreeDir(kind, path)).empty()) empty = false;
    if (!empty) { g_App.status = path + " still has other files in it, so it stays"; return; }
    for (const char* kind : { kSurvDir, kAsmDir })
        if (RemoveDirectoryA(TreeDir(kind, path).c_str())) RecRemovedDir(TreeDir(kind, path));
    const int at = FolderIndex(path);
    if (at >= 0) g_App.folders.erase(g_App.folders.begin() + at);
    MarkFoldersChanged();
    g_App.selection.clear();
    g_App.status = "Ungrouped " + path;
}

// -----------------------------------------------------------------------------
// Deleting
//
// The rows go at once. The files go to the Recycle Bin, and their bytes stay in
// the safe room so Ctrl+Z can write them back exactly.
// -----------------------------------------------------------------------------
static bool SnapshotFile(const std::string& p, FileStep& b)
{
    FileBlob f;
    f.path = p;
    if (!ReadFileBytes(p, f.bytes)) return false;
    b.writes.push_back(std::move(f));
    return true;
}

static void SnapshotTree(const std::string& dir, FileStep& b, int depth = 0)
{
    b.mkdirs.push_back(dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(JoinPath(dir, "*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    std::vector<std::string> subs;
    do {
        const std::string n = fd.cFileName;
        if (n == "." || n == "..") continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) subs.push_back(n);
        else SnapshotFile(JoinPath(dir, n), b);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    if (depth < 16) for (const std::string& s : subs) SnapshotTree(JoinPath(dir, s), b, depth + 1);
}

static void DeleteRefs(const std::vector<Ref>& refs)
{
    if (!HasWorkspace()) return;
    FlushEditorToModel();
    AppState& S = g_App;

    // what goes: folders (not counting one inside another that goes), groups
    // and zombies (picked, or inside a folder that goes), lone survivors
    std::vector<std::string> folders;
    for (const Ref& r : refs)
        if (IsFolderRef(r) && r.slot < (int)S.folders.size()) folders.push_back(S.folders[r.slot].path);
    std::vector<std::string> topFolders;
    for (const std::string& f : folders)
    {
        bool inside = false;
        for (const std::string& g : folders) if (ToLower(g) != ToLower(f) && FolderUnder(f, g)) inside = true;
        bool dup = false;
        for (const std::string& t : topFolders) if (ToLower(t) == ToLower(f)) dup = true;
        if (!inside && !dup) topFolders.push_back(f);
    }
    auto underGone = [&](const std::string& folder) {
        for (const std::string& f : topFolders) if (!folder.empty() && FolderUnder(folder, f)) return true;
        return false;
    };

    std::set<int> groups, zombies;
    for (const Ref& r : refs)
        if (!IsFolderRef(r) && !IsZombieRef(r) && r.player >= 0 && r.player < (int)S.players.size() && r.slot == -1)
            groups.insert(r.player);
    for (int p = 0; p < (int)S.players.size(); p++) if (underGone(S.players[p].folder)) groups.insert(p);
    for (const Ref& r : refs) if (IsZombieRef(r) && r.slot < (int)S.zombies.size()) zombies.insert(r.slot);
    for (int z = 0; z < (int)S.zombies.size(); z++) if (underGone(S.zombies[z].folder)) zombies.insert(z);

    std::set<std::pair<int, int>> lone;        // survivors whose group stays
    for (const Ref& r : refs)
        if (!IsFolderRef(r) && !IsZombieRef(r) && r.player >= 0 && r.player < (int)S.players.size() &&
            r.slot >= 0 && r.slot < kSlotCount && !groups.count(r.player) && S.players[r.player].slots[r.slot].present)
            lone.insert(std::make_pair(r.player, r.slot));

    if (topFolders.empty() && groups.empty() && lone.empty() && zombies.empty())
    { S.status = "Nothing selected to delete"; return; }

    FileStep back;
    std::vector<std::string> recycle;
    for (const std::string& f : topFolders)
        for (const char* kind : { kSurvDir, kAsmDir })
            if (DirExists(TreeDir(kind, f))) { SnapshotTree(TreeDir(kind, f), back); recycle.push_back(TreeDir(kind, f)); }

    // a survivor's own files -- with what was typed since the last save in them
    std::map<std::string, const Survivor*> typed;
    auto take = [&](const Survivor& sv, bool filesToo) {
        if (!sv.present) return;
        if (sv.dirty && !sv.asmPath.empty()) typed[ToLower(sv.asmPath)] = &sv;
        if (!filesToo) return;                       // they went with their folder
        for (const std::string& path : { sv.asmPath, sv.binPath })
            if (!path.empty() && PathExists(path) && SnapshotFile(path, back)) recycle.push_back(path);
    };
    std::string home;
    bool haveHome = false;
    auto from = [&](const std::string& f) { if (!haveHome) { home = f; haveHome = true; } };
    if (!topFolders.empty()) from(FolderParent(topFolders[0]));
    for (int p : groups)
    {
        const bool gone = underGone(S.players[p].folder);
        if (!gone) from(S.players[p].folder);
        for (const Survivor& sv : S.players[p].slots) take(sv, !gone);
    }
    for (const std::pair<int, int>& ls : lone) { from(S.players[ls.first].folder); take(S.players[ls.first].slots[ls.second], true); }
    for (int zi : zombies)
    {
        const bool gone = underGone(S.zombies[zi].folder);
        if (!gone) from(S.zombies[zi].folder);
        take(S.zombies[zi].sv, !gone);
    }
    for (auto& t : typed)
    {
        bool have = false;
        for (FileBlob& b : back.writes) if (ToLower(b.path) == t.first) { b.bytes = t.second->code; have = true; }
        if (!have) back.writes.push_back({ t.second->asmPath, t.second->code });
    }
    if (g_Rec)
    {
        g_Rec->mkdirs = back.mkdirs;
        g_Rec->writes = std::move(back.writes);
    }

    // the lists
    SelectionMemo memo = RememberSelection();
    for (auto it = zombies.rbegin(); it != zombies.rend(); ++it) S.zombies.erase(S.zombies.begin() + *it);
    for (const std::pair<int, int>& ls : lone)
    {
        Survivor& sv = S.players[ls.first].slots[ls.second];
        sv = Survivor();
        sv.enabled = false;
    }
    std::set<int> drop = groups;
    for (const std::pair<int, int>& ls : lone)
        if (S.players[ls.first].LoadedCount() == 0) drop.insert(ls.first);
    for (auto it = drop.rbegin(); it != drop.rend(); ++it) S.players.erase(S.players.begin() + *it);
    for (int fi = (int)S.folders.size() - 1; fi >= 0; fi--)
        if (underGone(S.folders[fi].path)) S.folders.erase(S.folders.begin() + fi);
    MarkFoldersChanged();
    MarkPlayersChanged();
    RestoreSelection(memo);
    g_Rename = InlineRename();
    g_LastFolder = home;

    std::string what;
    auto part = [&what](int n, const char* one, const char* many) {
        if (!n) return;
        if (!what.empty()) what += ", ";
        what += std::to_string(n) + " " + (n == 1 ? one : many);
    };
    part((int)topFolders.size(), "folder", "folders");
    part((int)groups.size(), "group", "groups");
    part((int)lone.size(), "survivor", "survivors");
    part((int)zombies.size(), "zombie", "zombies");
    RecycleInBackground(recycle);
    g_GroupsFocus = true;
    S.status = "Deleted " + what + "  --  Ctrl+Z brings it back (it is in the Recycle Bin too)";
}

static void DeleteSelection()
{
    if (g_App.selection.empty()) { g_App.status = "Nothing selected"; return; }
    WsOp op;
    op.kind = WsOp::Delete;
    for (const Ref& r : g_App.selection) op.items.push_back(KeyOfRef(r));
    QueueWsOp(op);
}

// -----------------------------------------------------------------------------
// Taking a step back, and forward again
// -----------------------------------------------------------------------------
// One operation of RunWsOps: what it did to the files becomes the newest step
// of the safe room -- if it did anything.
struct StepScope
{
    FileStep step;
    bool     on;
    explicit StepScope(bool wanted) : on(wanted && HasWorkspace())
    {
        if (!on) return;
        step.state = WsStateText();
        g_Rec = &step;
    }
    ~StepScope()
    {
        if (!on) return;
        g_Rec = nullptr;
        if (step.Empty()) return;
        // "Moved 2 groups into Bots", without the hints that follow it
        step.what = g_App.status.substr(0, g_App.status.find(" -- "));
        while (!step.what.empty() && step.what.back() == ' ') step.what.pop_back();
        g_Undo.push_back(std::move(step));
        if (g_Undo.size() > kUndoSteps) g_Undo.erase(g_Undo.begin());
        g_Redo.clear();
    }
    StepScope(const StepScope&) = delete;
    StepScope& operator=(const StepScope&) = delete;
};

// Carries a step out and hands back the one that undoes it. The rows it touches
// are let go of first and read in again from where their files are afterwards.
static bool ApplyStep(const FileStep& st, FileStep& inv, std::string& why)
{
    AppState& S = g_App;
    FlushEditorToModel();
    for (const FileMove& m : st.moves)
    {
        if (!PathExists(m.from)) { why = FileNameOf(m.from) + " is not where it was any more"; return false; }
        if (ToLower(m.from) != ToLower(m.to) && PathExists(m.to)) { why = FileNameOf(m.to) + " is there again"; return false; }
    }
    for (const FileBlob& f : st.writes)
        if (PathExists(f.path)) { why = FileNameOf(f.path) + " is there again"; return false; }

    inv.what = st.what;
    inv.state = WsStateText();
    inv.rereads = st.rereads;
    const SelectionMemo memo = RememberSelection();
    bool openHit = false;

    // the rows whose files this touches
    std::unordered_set<std::string> roots;
    for (const FileMove& m : st.moves) roots.insert(ToLower(m.from));
    for (const std::string& p : st.removes) roots.insert(ToLower(p));
    for (const std::string& p : st.rereads) roots.insert(ToLower(p));
    auto touched = [&roots](const Survivor& sv) {
        for (const std::string& start : { sv.asmPath, sv.binPath })
            for (std::string p = ToLower(start); !p.empty(); p = ParentDir(p)) if (roots.count(p)) return true;
        return false;
    };
    auto letGo = [&](Survivor& sv) {
        if (!sv.present || !touched(sv)) return false;
        if (sv.dirty) WriteSurvivorFiles(sv);        // what was typed goes along
        if (SurvivorAt(S.open) == &sv) openHit = true;
        return true;
    };
    std::vector<std::pair<int, int>> slots;
    std::vector<int> zombies;
    for (int p = 0; p < (int)S.players.size(); p++)
        for (int k = 0; k < kSlotCount; k++) if (letGo(S.players[p].slots[k])) slots.push_back(std::make_pair(p, k));
    for (int z = 0; z < (int)S.zombies.size(); z++) if (letGo(S.zombies[z].sv)) zombies.push_back(z);

    // the disk
    for (const std::string& p : st.removes)
    {
        if (DirExists(p)) SnapshotTree(p, inv);
        else if (PathExists(p)) SnapshotFile(p, inv);
    }
    for (const std::string& d : st.mkdirs) MakeDirs(d, &inv.rmdirs);
    if (!DoMoves(st.moves, why)) { for (const std::string& d : inv.rmdirs) RemoveDirectoryA(d.c_str()); return false; }
    for (const FileMove& m : st.moves) inv.moves.insert(inv.moves.begin(), FileMove{ m.to, m.from });
    int failed = 0;
    { PERF("u.write");
    for (const FileBlob& f : st.writes)
    {
        if (MakeDirs(ParentDir(f.path), &inv.rmdirs) && WriteFileBytes(f.path, f.bytes)) inv.removes.push_back(f.path);
        else failed++;
    }
    }
    std::vector<std::string> bin;
    for (const std::string& p : st.removes) if (PathExists(p)) bin.push_back(p);
    RecycleInBackground(bin);
    RecycleWait();
    for (const std::string& d : st.rmdirs)
        if (RemoveDirectoryA(d.c_str())) inv.mkdirs.insert(inv.mkdirs.begin(), d);

    // the lists
    for (auto it = slots.rbegin(); it != slots.rend(); ++it)
    {
        S.players[it->first].slots[it->second] = Survivor();
        S.players[it->first].slots[it->second].enabled = false;
        if (S.players[it->first].LoadedCount() == 0) S.players.erase(S.players.begin() + it->first);
    }
    for (auto it = zombies.rbegin(); it != zombies.rend(); ++it) S.zombies.erase(S.zombies.begin() + *it);
    for (int fi = (int)S.folders.size() - 1; fi >= 0; fi--)
    {
        // a folder that moved comes back in under its new name (or its new case)
        for (const char* kind : { kSurvDir, kAsmDir })
        {
            bool gone = false;
            for (std::string p = ToLower(TreeDir(kind, S.folders[fi].path)); !p.empty() && !gone; p = ParentDir(p)) gone = roots.count(p) > 0;
            if (gone) { S.folders.erase(S.folders.begin() + fi); break; }
        }
    }
    MarkFoldersChanged();
    g_App.open = Ref();                              // the refs are stale until the selection is found again

    const WsState lay = ParseWsState(st.state);
    std::vector<RefKey> fresh;
    { PERF("u.read"); ReconcileWorkspace(&lay, &fresh); }

    // the war order is the list's order: put it back the way it was
    auto rank = [](const std::unordered_map<std::string, WsState::Group>& m, const std::string& k) {
        auto it = m.find(k);
        return it == m.end() ? INT_MAX : it->second.order;
    };
    std::stable_sort(S.players.begin(), S.players.end(), [&](const Player& a, const Player& b) {
        return rank(lay.groups, DiskKey(a.folder, a.name)) < rank(lay.groups, DiskKey(b.folder, b.name));
    });
    std::stable_sort(S.zombies.begin(), S.zombies.end(), [&](const Zombie& a, const Zombie& b) {
        auto za = lay.zombies.find(DiskKey(a.folder, a.sv.name, a.legacy)), zb = lay.zombies.find(DiskKey(b.folder, b.sv.name, b.legacy));
        return (za == lay.zombies.end() ? INT_MAX : za->second.order) < (zb == lay.zombies.end() ? INT_MAX : zb->second.order);
    });
    MarkPlayersChanged();

    SelectionMemo back = memo;
    if (openHit) back.open = RefKey();               // its row is a new one, picked below
    RestoreSelection(back);
    if (openHit) CloseEditorBuffer();
    if (!fresh.empty())
    {
        for (const RefKey& k : fresh) RevealFolder(k.kind == 2 ? FolderParent(k.folder) : k.folder);
        SelectKeys(fresh, openHit);
    }
    if (failed) why = std::to_string(failed) + " file(s) could not be written";
    return true;
}

static void StepBack(std::vector<FileStep>& from, std::vector<FileStep>& to, const char* said, const char* none)
{
    g_GroupsFocus = true;
    if (!HasWorkspace() || from.empty()) { g_App.status = none; return; }
    FileStep st = std::move(from.back());
    from.pop_back();
    FileStep inv;
    std::string why;
    if (!ApplyStep(st, inv, why))
    {
        // it can't be done any more, and keeping it would block the ones before it
        ReconcileWorkspace();
        g_App.status = "Can't take back \"" + st.what + "\": " + why;
        return;
    }
    to.push_back(std::move(inv));
    if (to.size() > kUndoSteps) to.erase(to.begin());
    g_App.status = said + st.what + (why.empty() ? std::string() : "  -- " + why);
}

// Survivors become zombies and zombies survivors: the files stay where they
// are, only what they are taken for changes.
static void SwapKind(const std::vector<RefKey>& items)
{
    FlushEditorToModel();
    WsState lay = ParseWsState(WsStateText());
    std::vector<int> dropPlayers, dropZombies;
    int toZombie = 0, toSurvivor = 0;
    std::string err;
    for (const RefKey& k : items)
    {
        const Ref r = RefOfKey(k);
        if (!r.Valid() || k.kind == 2) continue;
        if (k.kind == 1)
        {
            Zombie& z = g_App.zombies[r.slot];
            if (z.legacy)
            {
                // out of the old zombies directory first
                std::vector<FileMove> moves;
                if (PathExists(z.sv.asmPath)) moves.push_back({ z.sv.asmPath, AsmPathFor(z.folder, z.sv.name) });
                if (PathExists(z.sv.binPath)) moves.push_back({ z.sv.binPath, BinPathFor(z.folder, z.sv.name) });
                if (!DoMoves(moves, err)) continue;
                z.legacy = false;
                z.sv.asmPath = AsmPathFor(z.folder, z.sv.name);
                z.sv.binPath = BinPathFor(z.folder, z.sv.name);
            }
            if (z.sv.dirty) WriteSurvivorFiles(z.sv);
            lay.zombies.erase(DiskKey(z.folder, z.sv.name));
            std::string base; int index = 0;
            SplitIndexedStem(z.sv.name, base, index);
            WsState::Group g;
            g.tint = z.tint;
            g.tint2 = SlotTint(z.tint, 1);
            g.enabled = z.sv.enabled;
            g.bits = z.sv.enabled ? 3 : 0;
            lay.groups.emplace(DiskKey(z.folder, base), g);
            if (g_Rec) { g_Rec->rereads.push_back(z.sv.asmPath); g_Rec->rereads.push_back(z.sv.binPath); }
            dropZombies.push_back(r.slot);
            toSurvivor++;
        }
        else
        {
            Player& pl = g_App.players[r.player];
            lay.groups.erase(DiskKey(pl.folder, pl.name));
            for (int s = 0; s < kSlotCount; s++)
            {
                Survivor& sv = pl.slots[s];
                if (!sv.present) continue;
                if (sv.dirty) WriteSurvivorFiles(sv);
                WsState::Zomb z;
                z.speed = g_App.zombieSpeed;
                z.heavy = HeavyByName(sv.name);
                z.enabled = pl.enabled && sv.enabled;
                z.tint = (s == 1 && pl.twoTone) ? pl.tint2 : SlotTint(pl.tint, s);
                lay.zombies[DiskKey(pl.folder, sv.name)] = z;
                if (g_Rec) { g_Rec->rereads.push_back(sv.asmPath); g_Rec->rereads.push_back(sv.binPath); }
                toZombie++;
            }
            dropPlayers.push_back(r.player);
        }
    }
    if (dropPlayers.empty() && dropZombies.empty()) { g_App.status = err.empty() ? "Nothing to change" : "Not changed: " + err; return; }
    SelectionMemo memo = RememberSelection();
    std::sort(dropPlayers.begin(), dropPlayers.end());
    std::sort(dropZombies.begin(), dropZombies.end());
    dropPlayers.erase(std::unique(dropPlayers.begin(), dropPlayers.end()), dropPlayers.end());
    dropZombies.erase(std::unique(dropZombies.begin(), dropZombies.end()), dropZombies.end());
    for (auto it = dropPlayers.rbegin(); it != dropPlayers.rend(); ++it) g_App.players.erase(g_App.players.begin() + *it);
    for (auto it = dropZombies.rbegin(); it != dropZombies.rend(); ++it) g_App.zombies.erase(g_App.zombies.begin() + *it);
    MarkPlayersChanged();
    RestoreSelection(memo);
    std::vector<RefKey> fresh;
    ReconcileWorkspace(&lay, &fresh);
    SelectKeys(fresh, true);
    g_GroupsFocus = true;
    g_App.status = toZombie ? std::to_string(toZombie) + (toZombie == 1 ? " survivor is a zombie now" : " survivors are zombies now")
                            : std::to_string(toSurvivor) + (toSurvivor == 1 ? " zombie is a survivor now" : " zombies are survivors now");
}

// -----------------------------------------------------------------------------
// Bringing files in: pasted, dropped, or copied out
// -----------------------------------------------------------------------------
struct Incoming
{
    std::string src, folder, stem, base;
    int  index = 0;
    bool source = false;
    bool zombie = false;
    bool held = false;            // `bytes` has the file: src may be gone by now
    std::string bytes;
    int  key = -1;                // the row it was copied with (ClipState::keys)
    std::string fromFolder;       // and the folder it was in then
};

// This workspace's own files, by lower-case path, and whether each is a zombie's.
static std::unordered_map<std::string, bool> OwnFiles()
{
    std::unordered_map<std::string, bool> own;
    for (const Player& pl : g_App.players)
        for (const Survivor& sv : pl.slots)
            if (sv.present) { own[ToLower(sv.asmPath)] = false; own[ToLower(sv.binPath)] = false; }
    for (const Zombie& z : g_App.zombies) { own[ToLower(z.sv.asmPath)] = true; own[ToLower(z.sv.binPath)] = true; }
    return own;
}

// Whether a file that comes in is a zombie. One of this workspace's own files is
// what it is here; any other goes by its name, as a file on disk does.
static bool SourceIsZombie(const std::string& path, const std::unordered_map<std::string, bool>& own)
{
    auto it = own.find(ToLower(path));
    return it != own.end() ? it->second : ToLower(FileNameOf(path)).compare(0, 3, "zom") == 0;
}

static void CollectIncoming(const std::string& pathIn, const std::string& folder, bool zombie,
                            const std::unordered_map<std::string, bool>& own,
                            std::vector<Incoming>& out, int depth, int& skipped)
{
    std::string path = pathIn;
    while (path.size() > 3 && (path.back() == '\\' || path.back() == '/')) path.pop_back();
    const DWORD a = GetFileAttributesA(path.c_str());
    if (a == INVALID_FILE_ATTRIBUTES) { skipped++; return; }
    if (a & FILE_ATTRIBUTE_DIRECTORY)
    {
        if (depth > 8) return;
        const std::string leaf = FileNameOf(path), low = ToLower(leaf);
        std::string sub = folder;
        bool z = zombie;
        if (low == kZombDir) z = true;
        else if (low == kSurvDir || low == kAsmDir) { /* its contents go where it was dropped */ }
        else
        {
            const std::string clean = CleanFolderName(leaf);
            if (clean.empty() || clean[0] == '.') return;
            sub = FolderJoin(folder, clean);
        }
        for (const std::string& f : ListDirFiles(path)) CollectIncoming(f, sub, z, own, out, depth + 1, skipped);
        for (const std::string& d : ListSubDirs(path)) CollectIncoming(JoinPath(path, d), sub, z, own, out, depth + 1, skipped);
        return;
    }
    if (IsHiddenAttr(a)) return;
    const std::string fn = FileNameOf(path), ext = ExtOf(fn);
    Incoming in;
    in.src = path; in.folder = folder; in.zombie = zombie || SourceIsZombie(path, own);
    if (ext == ".asm" || ext == ".s")
    {
        if (FileSizeOf(path) > 256 * 1024) { skipped++; return; }
        in.source = true;
    }
    else if (ext.empty())
    {
        const long long n = FileSizeOf(path);
        if (n <= 0 || n > 512) { skipped++; return; }      // a warrior is at most 512 bytes
    }
    else { skipped++; return; }
    in.stem = StemOf(fn);
    SplitIndexedStem(in.stem, in.base, in.index);
    out.push_back(in);
}

// What was last copied or cut here. The files are held whole, so a paste works
// even when the originals have been deleted since; the clipboard itself gets
// their paths, for Explorer. It is ours for as long as nobody else writes to
// the clipboard (its sequence number says so).
struct ClipState
{
    std::vector<RefKey>   keys;       // the rows
    std::vector<Incoming> files;
    WsState               state;      // what those rows were like
    std::string           root;       // the workspace they are from
    DWORD                 seq = 0;
    bool                  cut = false;
    std::set<std::string> cutRows;    // RowId of each cut row, to draw them pale
};
static ClipState g_Clip;

static std::string RowId(const RefKey& k)
{
    return std::to_string(k.kind) + "|" + ToLower(k.folder) + "|" + ToLower(k.name) + "|" + std::to_string(k.slot);
}

#ifdef CWEST_TEST_HOOKS
// Test builds leave the machine's real clipboard alone.
static DWORD g_TestClipSeq = 1;
static DWORD ClipSeq() { return g_TestClipSeq; }
#else
static DWORD ClipSeq() { return GetClipboardSequenceNumber(); }
#endif
static bool ClipIsOurs() { return !g_Clip.files.empty() && g_Clip.seq == ClipSeq(); }

// Whether a row is waiting to be moved by the next paste. Asked for every row
// drawn, so the answer to "is the clipboard still ours" is kept for a frame.
static bool IsCutRow(const Ref& r)
{
    if (!g_Clip.cut || g_Clip.cutRows.empty()) return false;
    static int frame = -1;
    static bool ours = false;
    if (frame != g_FrameNo) { frame = g_FrameNo; ours = ClipIsOurs() && ToLower(g_Clip.root) == ToLower(WsRoot()); }
    if (!ours) return false;
    RefKey k = KeyOfRef(r);
    if (g_Clip.cutRows.count(RowId(k))) return true;
    if (k.kind == 0 && k.slot >= 0) { k.slot = -1; return g_Clip.cutRows.count(RowId(k)) > 0; }
    return false;
}

// Puts warrior files into the workspace. Files arrive the way the workspace
// keeps them -- source under assembly, machine code under survivors -- and a
// group or zombie whose name is taken where it lands gets "copy" added.
static void ImportItems(const std::vector<Incoming>& in, int skipped, const std::string& folder, const WsState* from)
{
    if (in.empty())
    {
        g_App.status = skipped ? "Nothing to bring in: " + std::to_string(skipped) + " file(s) are not warriors"
                               : "Nothing to bring in";
        return;
    }

    std::map<std::string, std::set<std::string>> takenG, takenZ;   // per folder
    std::map<std::string, std::string> renamed;                    // kind|folder|name -> new name
    std::vector<RefKey> landed;
    WsState lay = ParseWsState(WsStateText());
    int copied = 0;
    for (const Incoming& f : in)
    {
        const std::string fkey = ToLower(f.folder);
        const std::string old = f.zombie ? f.stem : f.base;
        std::set<std::string>& taken = f.zombie ? takenZ[fkey] : takenG[fkey];
        const std::string key = (f.zombie ? "z|" : "g|") + fkey + "|" + ToLower(old);
        if (!renamed.count(key))
        {
            taken = f.zombie ? TakenStems(f.folder) : TakenGroupNames(f.folder);
            const std::string nb = taken.count(ToLower(old)) ? UniqueName(old + " copy", taken, " ") : old;
            renamed[key] = nb;
            RefKey k;
            k.kind = f.zombie ? 1 : 0; k.folder = f.folder; k.name = nb; k.slot = f.zombie ? 0 : -1;
            landed.push_back(k);
            // what it was like where it came from, or what a new one is like
            if (f.zombie)
            {
                WsState::Zomb z;
                z.speed = g_App.zombieSpeed;
                z.heavy = HeavyByName(f.stem);
                z.tint  = kPlayerTints[(g_App.zombies.size() + landed.size() + 2) % (sizeof(kPlayerTints) / sizeof(kPlayerTints[0]))];
                if (from)
                    for (int legacy = 0; legacy < 2; legacy++)
                    {
                        auto it = from->zombies.find(DiskKey(f.fromFolder, f.stem, legacy != 0));
                        if (it != from->zombies.end()) { z = it->second; break; }
                    }
                lay.zombies[DiskKey(f.folder, nb)] = z;
            }
            else
            {
                WsState::Group g;
                g.tint = DefaultGroupTint(nb);
                g.tint2 = SlotTint(g.tint, 1);
                if (from && nb == old)
                {
                    auto it = from->groups.find(DiskKey(f.fromFolder, old));
                    if (it != from->groups.end()) g = it->second;
                }
                lay.groups[DiskKey(f.folder, nb)] = g;
            }
        }
        const std::string nb = renamed[key];
        const std::string stem = (f.zombie || nb == old) ? (f.zombie ? nb : f.stem)
                               : (f.index >= 1 && f.index <= kSlotCount) ? SurvivorStem(nb, f.index - 1) : nb;
        const std::string dst = f.source ? AsmPathFor(f.folder, stem) : BinPathFor(f.folder, stem);
        MakeDirs(TreeDir(kSurvDir, f.folder));
        MakeDirs(TreeDir(kAsmDir, f.folder));
        if (!MakeDirs(ParentDir(dst)) || PathExists(dst)) { skipped++; continue; }
        const bool ok = f.held ? WriteFileBytes(dst, f.bytes) : CopyFileA(f.src.c_str(), dst.c_str(), TRUE) != 0;
        if (!ok) { skipped++; continue; }
        copied++;
        // both forms: whichever did not come along is made from the other
        RecCreated(AsmPathFor(f.folder, stem));
        RecCreated(BinPathFor(f.folder, stem));
    }

    ReconcileWorkspace(&lay);
    for (const RefKey& k : landed) RevealFolder(k.folder);
    SelectKeys(landed, true);
    g_GroupsFocus = true;
    g_App.status = "Brought in " + std::to_string(copied) + " file(s)" +
                   (folder.empty() ? std::string() : " into " + folder) +
                   (skipped ? "  -- skipped " + std::to_string(skipped) + " that are not warriors" : std::string());
}

static void ImportIntoWorkspace(const std::vector<std::string>& paths, const std::string& folder)
{
    if (!HasWorkspace()) { g_App.status = "Open a workspace first"; return; }
    std::vector<Incoming> in;
    int skipped = 0;
    const std::unordered_map<std::string, bool> own = OwnFiles();
    for (const std::string& p : paths) CollectIncoming(p, folder, false, own, in, 0, skipped);
    ImportItems(in, skipped, folder, NULL);
}

static void PasteFromClipboard(const std::string& folder)
{
    if (!HasWorkspace()) { g_App.status = "Open a workspace first"; return; }
    if (ClipIsOurs())
    {
        // cut rows that are still here simply move; whatever has gone since
        // (deleted, or another workspace is open) is written from what was kept
        std::vector<RefKey> move;
        std::set<int> moved;
        if (g_Clip.cut && ToLower(g_Clip.root) == ToLower(WsRoot()))
            for (int i = 0; i < (int)g_Clip.keys.size(); i++)
            {
                const Ref r = RefOfKey(g_Clip.keys[(size_t)i]);
                const Survivor* sv = SurvivorAt(r);
                if (!r.Valid() || (sv && !sv->present)) continue;
                move.push_back(g_Clip.keys[(size_t)i]);
                moved.insert(i);
            }
        std::vector<Incoming> in;
        for (const Incoming& f : g_Clip.files)
        {
            if (moved.count(f.key)) continue;
            in.push_back(f);
            in.back().folder = f.folder.empty() ? folder : FolderJoin(folder, f.folder);
        }
        std::string said;
        if (!move.empty())
        {
            for (const RefKey& k : move)
                if (k.kind == 2 && FolderUnder(folder, k.folder) && !folder.empty()) { g_App.status = "A folder can't go inside itself"; return; }
            MoveItemsTo(move, folder);
            said = g_App.status;
        }
        if (!in.empty()) { ImportItems(in, 0, folder, &g_Clip.state); if (!said.empty()) g_App.status = said + "; " + g_App.status; }
        if (g_Clip.cut)
        {
            // a cut is pasted once
            g_Clip = ClipState();
#ifndef CWEST_TEST_HOOKS
            if (OpenClipboard(g_Hwnd)) { EmptyClipboard(); CloseClipboard(); }
#endif
        }
        return;
    }

    std::vector<std::string> paths;
#ifdef CWEST_TEST_HOOKS
    // test builds: the "clipboard" is testpaste.txt beside the exe, a path per line
    {
        std::string list;
        if (ReadTextFile(ExeDir() + "testpaste.txt", list))
        {
            size_t pos = 0;
            while (pos < list.size())
            {
                size_t nl = list.find('\n', pos);
                if (nl == std::string::npos) nl = list.size();
                const std::string p = list.substr(pos, nl - pos);
                if (!p.empty()) paths.push_back(p);
                pos = nl + 1;
            }
            ImportIntoWorkspace(paths, folder);
        }
        return;
    }
#endif
    if (OpenClipboard(g_Hwnd))
    {
        HANDLE h = GetClipboardData(CF_HDROP);
        if (h)
        {
            HDROP drop = (HDROP)h;
            const UINT n = DragQueryFileA(drop, 0xFFFFFFFF, NULL, 0);
            for (UINT i = 0; i < n; i++)
            {
                char buf[MAX_PATH * 2] = "";
                if (DragQueryFileA(drop, i, buf, sizeof(buf))) paths.push_back(buf);
            }
        }
        CloseClipboard();
    }
    if (paths.empty())
    {
        g_App.status = "Nothing to paste -- copy warrior files in Explorer (or groups here) first";
        return;
    }
    ImportIntoWorkspace(paths, folder);
}

// The selection's files onto the clipboard, the way Explorer puts them there --
// so they paste back in here as copies (or, cut, move), or into any Explorer
// window.
static void SelectionToClipboard(bool cut)
{
    if (!HasWorkspace()) return;
    FlushEditorToModel();
    if (g_App.autoSave) SaveDirty();            // what was just typed is copied too
    std::vector<RefKey> keys;
    {
        // a row that goes with another picked one is not picked twice
        std::vector<std::string> folders;
        std::set<std::string> groups;
        for (const Ref& r : g_App.selection)
        {
            const RefKey k = KeyOfRef(r);
            if (k.kind == 2) folders.push_back(k.folder);
            if (k.kind == 0 && k.slot < 0) groups.insert(DiskKey(k.folder, k.name));
        }
        for (const Ref& r : g_App.selection)
        {
            const RefKey k = KeyOfRef(r);
            if (k.kind < 0) continue;
            bool with = false;
            for (const std::string& f : folders)
                if (FolderUnder(k.folder, f) && (k.kind != 2 || ToLower(k.folder) != ToLower(f))) with = true;
            if (k.kind == 0 && k.slot >= 0)
            {
                if (groups.count(DiskKey(k.folder, k.name)) || !SurvivorAt(r) || !SurvivorAt(r)->present) with = true;
            }
            if (!with) keys.push_back(k);
        }
    }

    ClipState clip;
    clip.state = ParseWsState(WsStateText());
    clip.root = WsRoot();
    clip.cut = cut;
    std::vector<std::string> paths;
    const std::unordered_map<std::string, bool> own = OwnFiles();
    for (const RefKey& k : keys)
    {
        const Ref r = RefOfKey(k);
        if (!r.Valid()) continue;
        const size_t first = clip.files.size();
        int skipped = 0;
        auto add = [&](const std::string& p) {
            if (p.empty() || !PathExists(p)) return;
            paths.push_back(p);
            CollectIncoming(p, std::string(), false, own, clip.files, 0, skipped);
        };
        if (k.kind == 2) { add(TreeDir(kSurvDir, k.folder)); add(TreeDir(kAsmDir, k.folder)); }
        else if (k.kind == 1) { add(g_App.zombies[r.slot].sv.binPath); add(g_App.zombies[r.slot].sv.asmPath); }
        else
            for (int s = 0; s < kSlotCount; s++)
            {
                const Survivor& sv = g_App.players[r.player].slots[s];
                if (!sv.present || (k.slot >= 0 && k.slot != s)) continue;
                add(sv.binPath);
                add(sv.asmPath);
            }
        const std::string up = k.kind == 2 ? FolderParent(k.folder) : k.folder;
        for (size_t i = first; i < clip.files.size(); i++)
        {
            Incoming& f = clip.files[i];
            f.key = (int)clip.keys.size();
            f.held = ReadFileBytes(f.src, f.bytes);
            f.fromFolder = f.folder.empty() ? up : FolderJoin(up, f.folder);
        }
        clip.keys.push_back(k);
        clip.cutRows.insert(RowId(k));
    }
    if (paths.empty()) { g_App.status = cut ? "Nothing selected to cut" : "Nothing selected to copy"; return; }

#ifndef CWEST_TEST_HOOKS
    size_t chars = 0;
    for (const std::string& p : paths) chars += p.size() + 1;
    HGLOBAL mem = GlobalAlloc(GHND, sizeof(DROPFILES) + chars + 1);
    if (!mem) return;
    DROPFILES* df = (DROPFILES*)GlobalLock(mem);
    df->pFiles = sizeof(DROPFILES);
    df->fWide = FALSE;
    char* at = (char*)df + sizeof(DROPFILES);
    for (const std::string& p : paths) { memcpy(at, p.c_str(), p.size() + 1); at += p.size() + 1; }
    *at = 0;
    GlobalUnlock(mem);
    if (OpenClipboard(g_Hwnd))
    {
        EmptyClipboard();
        if (!SetClipboardData(CF_HDROP, mem)) GlobalFree(mem);
        // tells Explorer whether its paste copies or moves
        if (HGLOBAL eff = GlobalAlloc(GHND, sizeof(DWORD)))
        {
            *(DWORD*)GlobalLock(eff) = cut ? DROPEFFECT_MOVE : DROPEFFECT_COPY;
            GlobalUnlock(eff);
            if (!SetClipboardData(RegisterClipboardFormatA("Preferred DropEffect"), eff)) GlobalFree(eff);
        }
        CloseClipboard();
    }
    else GlobalFree(mem);
#endif
    clip.seq = ClipSeq();
    const std::string n = std::to_string((int)clip.files.size()) + (clip.files.size() == 1 ? " file" : " files");
    g_App.status = cut ? "Cut " + n + " -- pick a folder and Ctrl+V moves them there"
                       : "Copied " + n + " -- Ctrl+V pastes them as copies";
    g_Clip = std::move(clip);
}

static void CopySelectionToClipboard() { SelectionToClipboard(false); }
static void CutSelectionToClipboard()  { SelectionToClipboard(true); }

// -----------------------------------------------------------------------------
// The queue: changes asked for while the lists are being drawn
// -----------------------------------------------------------------------------
static std::vector<int> GroupIndicesOf(const std::vector<RefKey>& keys)
{
    std::vector<int> out;
    for (const RefKey& k : keys)
    {
        if (k.kind != 0) continue;
        RefKey g = k; g.slot = -1;
        const Ref r = RefOfKey(g);
        if (r.player >= 0 && std::find(out.begin(), out.end(), r.player) == out.end()) out.push_back(r.player);
    }
    return out;
}

static void RunWsOps()
{
    if (g_WsOps.empty()) return;
    std::vector<WsOp> ops;
    ops.swap(g_WsOps);
    { PERF("w.recycle"); RecycleWait(); }     // a deletion still on its way out has the disk first
    for (const WsOp& op : ops)
    {
        // opening, closing and undoing itself are not steps to take back
        const bool step = op.kind != WsOp::OpenWorkspace && op.kind != WsOp::PickWorkspace && op.kind != WsOp::CloseWorkspace &&
                          op.kind != WsOp::Undo && op.kind != WsOp::Redo && op.kind != WsOp::RunFolders;
        StepScope scope(step);
        switch (op.kind)
        {
        case WsOp::None: break;
        case WsOp::OpenWorkspace: OpenWorkspace(op.folder); break;
        case WsOp::PickWorkspace: PickWorkspace(); break;
        case WsOp::CloseWorkspace: CloseWorkspace(); break;
        case WsOp::MoveItems: MoveItemsTo(op.items, op.folder); break;
        case WsOp::Rename:
        {
            if (op.items.empty()) break;
            const RefKey& k = op.items[0];
            if (k.kind == 2) RenameFolder(k.folder, op.name);
            else
            {
                const Ref r = RefOfKey(k);
                if (IsZombieRef(r)) RenameZombie(r.slot, op.name);
                else if (r.player >= 0) RenameGroup(r.player, op.name);
            }
            break;
        }
        case WsOp::NewFolder: NewFolderIn(op.folder); break;
        case WsOp::NewGroup:  NewGroupIn(op.folder); break;
        case WsOp::NewZombie: NewZombieIn(op.folder); break;
        case WsOp::Ungroup:   UngroupFolder(op.folder); break;
        case WsOp::Delete:
        {
            std::vector<Ref> refs;
            for (const RefKey& k : op.items) { const Ref r = RefOfKey(k); if (r.Valid()) refs.push_back(r); }
            DeleteRefs(refs);
            break;
        }
        case WsOp::Undo:    StepBack(g_Undo, g_Redo, "Undone: ", "Nothing to undo in the workspace"); break;
        case WsOp::Redo:    StepBack(g_Redo, g_Undo, "Done again: ", "Nothing to redo in the workspace"); break;
        case WsOp::SwapKind: SwapKind(op.items); break;
        case WsOp::Import:  ImportIntoWorkspace(op.paths, op.folder); break;
        case WsOp::Paste:   PasteFromClipboard(op.folder); break;
        case WsOp::RunFolders:
        {
            std::vector<int> groups = GroupIndicesOf(op.items);
            CompetitionStartFolders(groups, op.paths);
            break;
        }
        case WsOp::SortLoose:
        {
            const int moved = SortFolderIntoSubfolders(WsRoot());
            ReconcileWorkspace();
            g_App.status = "Sorted " + std::to_string(moved) + " loose file(s) into the workspace";
            break;
        }
        }
    }
    WriteWsStateNow();             // which files are zombies is only written there
}

// -----------------------------------------------------------------------------
// The sort prompt
// -----------------------------------------------------------------------------
static void DrawSortPrompt()
{
    if (!g_SortPromptRoot.empty() && !ImGui::IsPopupOpen("Sort this folder?"))
        ImGui::OpenPopup("Sort this folder?");

    ImGui::SetNextWindowSize(ImVec2(440 * g_Scale, 0), ImGuiCond_Always);
    if (!ImGui::BeginPopupModal("Sort this folder?", NULL, ImGuiWindowFlags_NoResize)) return;

    ImGui::TextWrapped("%s has warrior files lying loose in it.", FileNameOf(g_SortPromptRoot).c_str());
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Text, Hex(Col::TextDim));
    ImGui::TextWrapped("A workspace keeps source in assembly and machine code in survivors. Sorting moves "
                       ".asm files into assembly, small files without an extension into survivors (one whose "
                       "name starts with \"zom\" is a zombie), and a directory of nothing but warriors in as "
                       "a folder of groups. Everything else stays where it is.");
    ImGui::PopStyleColor();
    ImGui::Spacing();

    static bool dontAsk = false;
    ImGui::Checkbox("Always sort, don't ask", &dontAsk);
    ImGui::Separator();

    const std::string root = g_SortPromptRoot;
    if (ImGui::Button("Sort and open", ImVec2(150 * g_Scale, 0)))
    {
        if (dontAsk) g_App.folderSortMode = 1;
        g_SortPromptRoot.clear();
        const int moved = SortFolderIntoSubfolders(root);
        OpenWorkspace(root);
        g_App.status += "  (sorted " + std::to_string(moved) + " file(s))";
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(100 * g_Scale, 0)))
    {
        g_SortPromptRoot.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}
