// =============================================================================
//  gui_testdrive.inl -- test builds only (CWEST_TEST_HOOKS): plays script.txt
//
//  A script beside the exe is run one line a frame, through ImGui's own input
//  queue, so a key or a click goes the way a real one does. tests/files.ps1
//  drives the groups bar with it. Lines:
//
//    wait <frames>            click <row>      ctrlclick <row>   shiftclick <row>
//    key <ctrl+shift+x>       type <text>      blank             (a click on empty space)
//    drag <row> => <row>      dump <file>      quit
//    swapkind <row>           survivors <-> zombies, as the menu does
//    drop <path> => <folder>  files from outside, as if dropped there
//    clickat <x> <y>          a click anywhere in the window
//    panel <name>             brings a panel to the front
//    round <n>                plays the war out and goes to that round
//    code <text>              replaces the open survivor's source, as typing would
//
//  A row is kind|folder|name|slot, as RowId writes it (lower case).
// =============================================================================
static std::map<std::string, ImVec4> g_TestRows;        // where each row was last drawn
static void TestRow(const Ref& r, const ImVec2& mn, const ImVec2& mx) { g_TestRows[RowId(KeyOfRef(r))] = ImVec4(mn.x, mn.y, mx.x, mx.y); }
static ImVec4 g_TestList;                               // and the list they are in

static void TestDump(const std::string& path)
{
    AppState& S = g_App;
    std::string o = "status " + S.status + "\n";
    for (const GroupFolder& f : S.folders) o += "folder " + f.path + (f.collapsed ? " shut\n" : " open\n");
    char b[96];
    for (const Player& p : S.players)
    {
        snprintf(b, sizeof(b), " %d%d on=%d tint=%06X\n", p.slots[0].present, p.slots[1].present, p.enabled ? 1 : 0, p.tint);
        o += "group " + p.folder + "|" + p.name + b;
    }
    for (const Zombie& z : S.zombies)
    {
        snprintf(b, sizeof(b), " x%d heavy=%d on=%d old=%d\n", z.speed, z.heavy, z.sv.enabled, z.legacy);
        o += "zombie " + z.folder + "|" + z.name + b;
    }
    for (const Ref& r : S.selection) o += "selected " + RowId(KeyOfRef(r)) + "\n";
    if (S.open.Valid()) o += "open " + RowId(KeyOfRef(S.open)) + "\n";
    snprintf(b, sizeof(b), "undo %d redo %d textinput %d focus %d\n", (int)g_Undo.size(), (int)g_Redo.size(),
             ImGui::GetIO().WantTextInput ? 1 : 0, g_GroupsFocus ? 1 : 0);
    WriteFileBytes(ExeDir() + path, o + b);
}

static void GameArm(bool keepSeed);

// Called between the platform's NewFrame and ImGui's.
static void TestDriveTick()
{
    static std::vector<std::string> lines;
    static size_t at = 0;
    static int wait = 40;                                // let the window settle
    static std::vector<std::function<void()>> queue;     // the rest of a click or a chord, a frame each
    static bool read = false;
    if (!read)
    {
        read = true;
        std::string t;
        if (ReadTextFile(ExeDir() + "script.txt", t))
        {
            std::istringstream is(t);
            std::string l;
            while (std::getline(is, l)) if (!l.empty() && l[0] != '#') lines.push_back(l);
        }
    }
    if (lines.empty()) return;
    if (!queue.empty()) { queue.front()(); queue.erase(queue.begin()); return; }
    if (wait > 0) { wait--; return; }
    if (at >= lines.size()) return;
    ImGuiIO& io = ImGui::GetIO();
    const std::string line = lines[at++];
    const size_t sp = line.find(' ');
    const std::string cmd = line.substr(0, sp), arg = sp == std::string::npos ? "" : line.substr(sp + 1);
    auto fail = [&](const std::string& why) { WriteFileBytes(ExeDir() + "script.err", line + ": " + why + "\n"); glfwSetWindowShouldClose(g_Window, 1); };
    auto centre = [&](const std::string& row, ImVec2& c) {
        auto it = g_TestRows.find(row);
        if (it == g_TestRows.end()) { fail("no such row"); return false; }
        c = ImVec2(it->second.x + (it->second.z - it->second.x) * 0.4f, (it->second.y + it->second.w) * 0.5f);
        return true;
    };
    auto clickAt = [&](ImVec2 c, ImGuiKey mod) {
        if (mod != ImGuiKey_None) io.AddKeyEvent(mod, true);
        io.AddMousePosEvent(c.x, c.y);
        queue.push_back([c] { ImGui::GetIO().AddMousePosEvent(c.x, c.y); });
        queue.push_back([c] { ImGui::GetIO().AddMousePosEvent(c.x, c.y); ImGui::GetIO().AddMouseButtonEvent(0, true); });
        queue.push_back([c] { ImGui::GetIO().AddMousePosEvent(c.x, c.y); ImGui::GetIO().AddMouseButtonEvent(0, false); });
        queue.push_back([mod] { if (mod != ImGuiKey_None) ImGui::GetIO().AddKeyEvent(mod, false); });
        wait = 4;
    };
    ImVec2 c;
    if (cmd == "wait") wait = atoi(arg.c_str());
    else if (cmd == "click")      { if (centre(arg, c)) clickAt(c, ImGuiKey_None); }
    else if (cmd == "ctrlclick")  { if (centre(arg, c)) clickAt(c, ImGuiMod_Ctrl); }
    else if (cmd == "shiftclick") { if (centre(arg, c)) clickAt(c, ImGuiMod_Shift); }
    else if (cmd == "clickat")    { float x = 0, y = 0; sscanf(arg.c_str(), "%f %f", &x, &y); clickAt(ImVec2(x, y), ImGuiKey_None); }
    else if (cmd == "blank")      clickAt(ImVec2((g_TestList.x + g_TestList.z) * 0.5f, g_TestList.w - 12.0f), ImGuiKey_None);
    else if (cmd == "drag")
    {
        const size_t to = arg.find(" => ");
        ImVec2 d;
        if (!centre(arg.substr(0, to), c) || !centre(arg.substr(to + 4), d)) return;
        for (int k = 0; k < 2; k++) queue.push_back([c] { ImGui::GetIO().AddMousePosEvent(c.x, c.y); });
        queue.push_back([] { ImGui::GetIO().AddMouseButtonEvent(0, true); });
        for (int k = 1; k <= 6; k++)
            queue.push_back([c, d, k] { ImGui::GetIO().AddMousePosEvent(c.x + (d.x - c.x) * k / 6.0f, c.y + (d.y - c.y) * k / 6.0f); });
        queue.push_back([d] { ImGui::GetIO().AddMousePosEvent(d.x, d.y); });
        queue.push_back([] { ImGui::GetIO().AddMouseButtonEvent(0, false); });
        wait = 4;
    }
    else if (cmd == "key")
    {
        std::vector<ImGuiKey> down;
        std::istringstream is(arg);
        std::string k;
        while (std::getline(is, k, '+'))
        {
            ImGuiKey key = ImGuiKey_None;
            if (k == "ctrl") key = ImGuiMod_Ctrl;
            else if (k == "shift") key = ImGuiMod_Shift;
            else if (k == "del") key = ImGuiKey_Delete;
            else if (k == "enter") key = ImGuiKey_Enter;
            else if (k == "esc") key = ImGuiKey_Escape;
            else if (k == "f2") key = ImGuiKey_F2;
            else if (k.size() == 1 && k[0] >= 'a' && k[0] <= 'z') key = (ImGuiKey)(ImGuiKey_A + (k[0] - 'a'));
            if (key == ImGuiKey_None) { fail("no such key"); return; }
            down.push_back(key);
        }
        for (ImGuiKey key : down) io.AddKeyEvent(key, true);
        queue.push_back([down] { for (size_t i = down.size(); i-- > 0; ) ImGui::GetIO().AddKeyEvent(down[i], false); });
        wait = 4;
    }
    else if (cmd == "type") { io.AddInputCharactersUTF8(arg.c_str()); wait = 3; }
    else if (cmd == "code")
    {
        g_App.editor.SelectAll();
        g_App.editor.Delete();
        g_App.editor.InsertText(arg + "\n");
        FlushEditorToModel();
    }
    else if (cmd == "swapkind")
    {
        for (const Player& p : g_App.players)
        {
            RefKey k; k.kind = 0; k.folder = p.folder; k.name = p.name;
            if (RowId(k) == arg) { WsOp op; op.kind = WsOp::SwapKind; op.items.push_back(k); QueueWsOp(op); }
        }
        for (int z = 0; z < (int)g_App.zombies.size(); z++)
        {
            Ref r; r.player = kZombiePlayer; r.slot = z;
            if (RowId(KeyOfRef(r)) == arg) { WsOp op; op.kind = WsOp::SwapKind; op.items.push_back(KeyOfRef(r)); QueueWsOp(op); }
        }
        wait = 3;
    }
    else if (cmd == "drop")
    {
        const size_t to = arg.find(" => ");
        WsOp op;
        op.kind = WsOp::Import;
        op.paths.push_back(arg.substr(0, to));
        op.folder = arg.substr(to + 4);
        QueueWsOp(op);
        wait = 3;
    }
    else if (cmd == "panel") ImGui::SetWindowFocus(arg.c_str());
    else if (cmd == "round")
    {
        g_App.game.seekRoundWhenReady(atoi(arg.c_str()));
        GameArm(true);
        wait = 120;
    }
    else if (cmd == "dump") TestDump(arg);
    else if (cmd == "quit") glfwSetWindowShouldClose(g_Window, 1);
    else fail("no such command");
}
