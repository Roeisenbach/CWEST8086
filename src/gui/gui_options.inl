// =============================================================================
//  gui_options.inl -- options window
//
//  Included once from main.cpp, after the editor helpers so it can assemble and
//  disassemble while it walks a folder.
// =============================================================================
// -----------------------------------------------------------------------------
// Helpers the options window and the open-folder flow share
// -----------------------------------------------------------------------------
static void RelistAllSurvivors()
{
    for (Player& pl : g_App.players)
        for (int k = 0; k < kSlotCount; k++)
        {
            Survivor& sv = pl.slots[k];
            // only a listing nobody has written down: real source is left alone
            if (sv.present && !sv.bin.empty() && !sv.dirty && sv.asmTime == 0) ListSurvivor(sv, sv.bin);
        }
    for (Zombie& z : g_App.zombies)
        if (z.sv.present && !z.sv.bin.empty() && !z.sv.dirty && z.sv.asmTime == 0) ListSurvivor(z.sv, z.sv.bin);
    Ref keep = g_App.open; g_App.open = Ref(); OpenInEditor(keep);
}

// =============================================================================
//  Options window
//
//  A rail of sections down the left and the chosen section on the right, as a
//  column of cards. Every setting is one row of a card: what it is -- and,
//  dimmer underneath, what it does -- on the left, its control on the right.
//  The helpers below are that vocabulary; DrawOptionsWindow only spells the
//  settings out with it.
// =============================================================================

// Theme changes asked for while the window is being drawn are applied after it
// is closed: ApplyTheme() rebuilds the whole style, which must not happen with
// this window's own style pushes still on the stack.
static int g_OptThemeAction = -2;          // -2 nothing, -1 re-apply the palette, >= 0 that preset

static bool EditColour(const char* id, unsigned* v, ImGuiColorEditFlags flags = 0)
{
    float c[3] = { ((*v >> 16) & 0xFF) / 255.0f,
                   ((*v >>  8) & 0xFF) / 255.0f,
                   ( *v        & 0xFF) / 255.0f };
    if (!ImGui::ColorEdit3(id, c, flags)) return false;
    *v = ((unsigned)(c[0] * 255.0f + 0.5f) << 16) |
         ((unsigned)(c[1] * 255.0f + 0.5f) <<  8) |
          (unsigned)(c[2] * 255.0f + 0.5f);
    return true;
}

// Explanatory text: dim, a little smaller than the labels, wrapped.
static void OptNote(const char* fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    ImGui::PushFont(NULL, ImGui::GetFontSize() * 0.9f);
    ImGui::PushStyleColor(ImGuiCol_Text, Hex(Col::TextDim));
    ImGui::TextWrappedV(fmt, args);
    ImGui::PopStyleColor();
    ImGui::PopFont();
    va_end(args);
}

// The heading of a whole section, at the top of the right-hand side.
static void OptSectionTitle(const char* title, const char* blurb)
{
    ImGui::PushFont(NULL, ImGui::GetFontSize() * 1.45f);
    ImGui::TextUnformatted(title);
    ImGui::PopFont();
    OptNote("%s", blurb);
    ImGui::Dummy(ImVec2(0, 2 * g_Scale));
}

// ---- cards ------------------------------------------------------------------
static int g_OptRows = 0;                  // rows drawn so far in the open card

// A titled, rounded panel that grows to fit what is put in it. Always paired
// with OptCardEnd().
static void OptCard(const char* title)
{
    ImGui::Dummy(ImVec2(0, 5 * g_Scale));
    ImGui::PushFont(NULL, ImGui::GetFontSize() * 0.86f);
    ImGui::TextColored(Hex(Col::TextDim), "%s", title);
    ImGui::PopFont();

    ImGui::PushStyleColor(ImGuiCol_ChildBg, Hex(Col::Bg1));
    ImGui::PushStyleColor(ImGuiCol_Border, Hex(Col::Line));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10.0f * g_Scale);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14 * g_Scale, 10 * g_Scale));
    ImGui::BeginChild(title, ImVec2(0, 0),
                      ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY |
                      ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    // all four are read when the child begins; nothing inside should inherit them
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
    g_OptRows = 0;
}

static void OptCardEnd()
{
    ImGui::EndChild();
}

// The hairline between two rows of a card; nothing above the first.
static void OptDivide()
{
    if (g_OptRows++ == 0) return;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float  w = ImGui::GetContentRegionAvail().x;
    ImGui::GetWindowDrawList()->AddLine(ImVec2(p.x, p.y + 2 * g_Scale), ImVec2(p.x + w, p.y + 2 * g_Scale),
                                        HexU(Col::Line, 0.65f));
    ImGui::Dummy(ImVec2(0, 5 * g_Scale));
}

// One setting. Draws the text half and leaves the cursor where a control
// `ctrlW` wide belongs, level with the middle of the text -- a control `ctrlH`
// tall when it is not one frame high. Returns true when the text half was
// clicked, so a switch can be flipped from its label.
static bool OptRow(const char* label, const char* note, float ctrlW, float ctrlH = 0.0f)
{
    OptDivide();
    const float  full   = ImGui::GetContentRegionAvail().x;
    const ImVec2 start  = ImGui::GetCursorScreenPos();
    const float  textW  = ImMax(90.0f * g_Scale, full - ctrlW - 18.0f * g_Scale);
    const float  frameH = ctrlH > 0.0f ? ctrlH : ImGui::GetFrameHeight();
    const bool   hasNote = note && note[0];

    ImGui::BeginGroup();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + textW);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 2 * g_Scale));
    // with nothing under it, the label sits level with its control
    if (!hasNote) ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    if (hasNote)
    {
        ImGui::PushFont(NULL, ImGui::GetFontSize() * 0.9f);
        ImGui::PushStyleColor(ImGuiCol_Text, Hex(Col::TextDim));
        ImGui::TextUnformatted(note);
        ImGui::PopStyleColor();
        ImGui::PopFont();
    }
    ImGui::PopStyleVar();
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
    const bool  clicked = ImGui::IsItemClicked();
    const float groupH  = ImGui::GetItemRectSize().y;

    ImGui::SameLine();
    ImGui::SetCursorScreenPos(ImVec2(start.x + full - ctrlW,
                                     start.y + ImMax(0.0f, (groupH - frameH) * 0.5f)));
    ImGui::SetNextItemWidth(ctrlW);
    return clicked;
}

// ---- controls ---------------------------------------------------------------
static float ToggleSwitchWidth()
{
    return ImFloor(ImFloor(ImGui::GetFrameHeight() * 0.72f) * 1.85f);
}

// A sliding on/off switch. `flip` flips it from outside -- its label was clicked.
static bool ToggleSwitch(const char* id, bool* v, bool flip = false)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float fh = ImGui::GetFrameHeight();
    const float h  = ImFloor(fh * 0.72f), w = ToggleSwitchWidth();
    const ImVec2 at = ImGui::GetCursorScreenPos();

    const bool changed = ImGui::InvisibleButton(id, ImVec2(w, fh)) || flip;
    if (changed) *v = !*v;
    const bool hovered = ImGui::IsItemHovered();

    // the knob eases across rather than jumping
    ImGuiStorage* st = ImGui::GetStateStorage();
    const ImGuiID key = ImGui::GetItemID();
    float t = st->GetFloat(key, *v ? 1.0f : 0.0f);
    t = ImClamp(t + (*v ? 1.0f : -1.0f) * ImGui::GetIO().DeltaTime * 9.0f, 0.0f, 1.0f);
    st->SetFloat(key, t);

    const ImVec2 p(at.x, at.y + ImFloor((fh - h) * 0.5f));
    const ImVec4 track = ImLerp(Hex(Col::Bg4), Hex(Col::Accent), t);
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), ImGui::GetColorU32(track), h * 0.5f);
    if (hovered)
        dl->AddRect(p, ImVec2(p.x + w, p.y + h), HexU(Col::Accent, 0.6f), h * 0.5f, 0, 1.5f);
    dl->AddCircleFilled(ImVec2(p.x + h * 0.5f + t * (w - h), p.y + h * 0.5f),
                        h * 0.5f - 2.5f * g_Scale, HexU(0xFFFFFF), 24);
    return changed;
}

static bool OptToggle(const char* label, bool* v, const char* note = NULL)
{
    const bool flip = OptRow(label, note, ToggleSwitchWidth());
    ImGui::PushID(label);
    const bool changed = ToggleSwitch("##sw", v, flip);
    ImGui::PopID();
    return changed;
}

static bool OptSliderF(const char* label, float* v, float lo, float hi, const char* fmt, const char* note = NULL)
{
    OptRow(label, note, 200 * g_Scale);
    ImGui::PushID(label);
    const bool changed = ImGui::SliderFloat("##v", v, lo, hi, fmt);
    ImGui::PopID();
    return changed;
}

static bool OptSliderI(const char* label, int* v, int lo, int hi, const char* note = NULL)
{
    OptRow(label, note, 200 * g_Scale);
    ImGui::PushID(label);
    const bool changed = ImGui::SliderInt("##v", v, lo, hi);
    ImGui::PopID();
    return changed;
}

static bool OptColour(const char* label, unsigned* v, const char* note = NULL)
{
    OptRow(label, note, ImGui::GetFrameHeight() * 1.9f);
    ImGui::PushID(label);
    const bool changed = EditColour("##c", v, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel);
    ImGui::PopID();
    return changed;
}

// A row whose control is a button: the label says what, the button does it.
static bool OptAction(const char* label, const char* button, const char* note = NULL)
{
    const float w = ImGui::CalcTextSize(button, NULL, true).x + ImGui::GetStyle().FramePadding.x * 2.0f + 8 * g_Scale;
    OptRow(label, note, w);
    ImGui::PushID(label);
    const bool hit = ImGui::Button(button, ImVec2(w, 0));
    ImGui::PopID();
    return hit;
}

// One-of-several as a strip of joined buttons, which is what a short list of
// radio buttons really is.
static float SegmentedWidth(const char* const* items, int n)
{
    float w = 0.0f;
    for (int i = 0; i < n; i++) w += ImGui::CalcTextSize(items[i]).x + 22 * g_Scale;
    return w;
}

// The strip is one item, and the segment under the mouse is worked out from
// where it is. A button per segment, each placed by hand, left the layout's
// cursor under the strip instead of under the row -- so beside a note longer
// than the strip is tall, the next row started on top of the note's last lines.
static bool Segmented(const char* id, int* v, const char* const* items, int n)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float h = ImGui::GetFrameHeight();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float r = 6 * g_Scale;
    const float total = SegmentedWidth(items, n);

    ImGui::PushID(id);
    const bool hit = ImGui::InvisibleButton("##seg", ImVec2(total, h));
    const bool hovStrip = ImGui::IsItemHovered();
    ImGui::PopID();
    const float mouseX = ImGui::GetIO().MousePos.x;
    auto segW = [&](int i) { return ImGui::CalcTextSize(items[i]).x + 22 * g_Scale; };

    int under = -1;
    if (hovStrip)
    {
        float x = at.x;
        for (int i = 0; i < n; i++)
        {
            const float w = segW(i);
            if (mouseX >= x && mouseX < x + w) { under = i; break; }
            x += w;
        }
    }
    bool changed = false;
    if (hit && under >= 0 && *v != under) { *v = under; changed = true; }

    dl->AddRectFilled(at, ImVec2(at.x + total, at.y + h), HexU(Col::Bg2), r);
    float x = at.x;
    for (int i = 0; i < n; i++)
    {
        const ImVec2 ts = ImGui::CalcTextSize(items[i]);
        const float  w  = segW(i);
        const bool on = (*v == i), hov = (under == i);
        if (on)       dl->AddRectFilled(ImVec2(x + 2, at.y + 2), ImVec2(x + w - 2, at.y + h - 2), HexU(Col::Accent, 0.9f), r - 1);
        else if (hov) dl->AddRectFilled(ImVec2(x + 2, at.y + 2), ImVec2(x + w - 2, at.y + h - 2), HexU(Col::Bg3), r - 1);
        dl->AddText(ImVec2(x + (w - ts.x) * 0.5f, at.y + (h - ts.y) * 0.5f),
                    HexU(on ? Col::Bg0 : (hov ? Col::Text : Col::TextDim)), items[i]);
        x += w;
    }
    return changed;
}

static bool OptSegmented(const char* label, int* v, const char* const* items, int n, const char* note = NULL)
{
    OptRow(label, note, SegmentedWidth(items, n));
    return Segmented(label, v, items, n);
}

// A combo over the fonts folder. `file` holds a file name; empty is the
// built-in choice, shown as `builtIn`. Picking one only flags the swap --
// ReloadFonts() runs it before the next frame.
static void FontPicker(const char* id, char* file, size_t cap, const char* builtIn)
{
    const std::string preview = file[0] ? FontDisplayName(file) : std::string(builtIn) + " (default)";
    if (!ImGui::BeginCombo(id, preview.c_str())) return;
    char def[96];
    snprintf(def, sizeof(def), "%s (default)", builtIn);
    if (ImGui::Selectable(def, file[0] == 0) && file[0])
    {
        file[0] = 0;
        g_FontsDirty = true;
    }
    for (const std::string& f : ListFontFiles())
    {
        const bool cur = (f == file);
        const std::string name = FontDisplayName(f) + "##" + f;
        if (ImGui::Selectable(name.c_str(), cur) && !cur)
        {
            snprintf(file, cap, "%s", f.c_str());
            g_FontsDirty = true;
        }
        if (cur) ImGui::SetItemDefaultFocus();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", f.c_str());
    }
    ImGui::EndCombo();
}

// A theme as a thumbnail of itself: its background, two panels, a few lines of
// its text and its accent colours, with the name underneath.
static bool ThemeTile(int i, bool selected, float w)
{
    const ThemeDef& t = kThemes[i];
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float u = g_Scale;
    const float h = ImFloor(w * 0.58f);
    ImGui::PushID(i);
    const BtnState b = BareButton("##theme", ImVec2(w, h + ImGui::GetTextLineHeight() + 6 * u));
    ImGui::PopID();

    const ImVec2 mn = b.mn, mx(b.mn.x + w, b.mn.y + h);
    const float r = 8 * u;
    dl->AddRectFilled(mn, mx, HexU(t.c[0]), r);
    dl->AddRectFilled(ImVec2(mn.x + 6 * u, mn.y + 6 * u), ImVec2(mn.x + 30 * u, mx.y - 6 * u), HexU(t.c[1]), 4 * u);
    dl->AddRectFilled(ImVec2(mn.x + 34 * u, mn.y + 6 * u), ImVec2(mx.x - 6 * u, mx.y - 6 * u), HexU(t.c[1]), 4 * u);
    for (int k = 0; k < 3; k++)
        dl->AddRectFilled(ImVec2(mn.x + 10 * u, mn.y + (12 + k * 10) * u),
                          ImVec2(mn.x + 26 * u, mn.y + (18 + k * 10) * u),
                          HexU(t.c[k == 0 ? 8 : (k == 1 ? 9 : 10)]), 2 * u);
    const float px = mn.x + 40 * u;
    dl->AddRectFilled(ImVec2(px, mn.y + 13 * u), ImVec2(px + 34 * u, mn.y + 17 * u), HexU(t.c[6]), 2 * u);
    dl->AddRectFilled(ImVec2(px, mn.y + 23 * u), ImVec2(px + 52 * u, mn.y + 27 * u), HexU(t.c[7]), 2 * u);
    // a scrap of the theme's arena: its lines, its core, and two warriors
    {
        const float c = 7 * u, g = 1.5f * u;
        const ImVec2 o(px, mx.y - 6 * u - 2 * c - g * 3);
        dl->AddRectFilled(o, ImVec2(o.x + 4 * c + g * 5, o.y + 2 * c + g * 3), HexU(t.c[14]), 2 * u);
        for (int yy = 0; yy < 2; yy++)
            for (int xx = 0; xx < 4; xx++)
            {
                const unsigned cc = (yy == 0 && xx == 1) ? t.c[8] : (yy == 1 && xx == 2) ? t.c[9] : t.c[13];
                const ImVec2 a(o.x + g + xx * (c + g), o.y + g + yy * (c + g));
                dl->AddRectFilled(a, ImVec2(a.x + c, a.y + c), HexU(cc), 1.5f * u);
            }
    }
    dl->AddRectFilled(ImVec2(mx.x - 30 * u, mx.y - 19 * u), ImVec2(mx.x - 12 * u, mx.y - 12 * u), HexU(t.c[8]), 3.5f * u);
    dl->AddRect(mn, mx, HexU(selected ? Col::Accent : (b.hovered ? Col::TextDim : Col::Line)), r, 0,
                selected ? 2.0f * u : 1.0f);

    const ImVec2 ns = ImGui::CalcTextSize(t.name);
    dl->PushClipRect(ImVec2(mn.x, mx.y), ImVec2(mx.x, b.mx.y), true);
    dl->AddText(ImVec2(mn.x + ImMax(0.0f, (w - ns.x) * 0.5f), mx.y + 4 * u),
                HexU(selected ? Col::Text : Col::TextDim), t.name);
    dl->PopClipRect();
    return b.clicked;
}

// Every palette slot as a swatch with its name, in as many columns as fit.
static void PaletteEditor()
{
    const float colW = 150 * g_Scale;
    const float baseX = ImGui::GetCursorPosX();
    const int   cols = ImMax(1, (int)(ImGui::GetContentRegionAvail().x / colW));
    bool edited = false;
    for (int i = 0; i < kPalCount; i++)
    {
        if (i % cols) ImGui::SameLine(baseX + (float)(i % cols) * colW);
        ImGui::PushID(i);
        if (EditColour(PalName(i), PalSlot(i), ImGuiColorEditFlags_NoInputs)) edited = true;
        ImGui::PopID();
    }
    if (edited) { g_App.themeIndex = kThemeCount; g_OptThemeAction = -1; }
}

// The little drawing beside each section's name in the rail.
static void OptRailIcon(ImDrawList* dl, int which, const ImVec2& c, float s, ImU32 col)
{
    const float t = 1.5f * g_Scale;
    switch (which)
    {
    case 0:   // appearance: a disc, half of it filled
        dl->AddCircle(c, s, col, 24, t);
        dl->PathArcTo(c, s, -IM_PI * 0.5f, IM_PI * 0.5f, 16);
        dl->PathFillConvex(col);
        break;
    case 1:   // files
        DrawGlyphFolder(dl, ImVec2(c.x, c.y - s * 0.1f), s, col);
        break;
    case 2:   // editor: lines of source
        dl->AddLine(ImVec2(c.x - s, c.y - s * 0.7f), ImVec2(c.x + s * 0.5f, c.y - s * 0.7f), col, t);
        dl->AddLine(ImVec2(c.x - s * 0.4f, c.y), ImVec2(c.x + s, c.y), col, t);
        dl->AddLine(ImVec2(c.x - s * 0.4f, c.y + s * 0.7f), ImVec2(c.x + s * 0.3f, c.y + s * 0.7f), col, t);
        break;
    case 3:   // debugger: a crosshair
        dl->AddCircle(c, s * 0.62f, col, 20, t);
        dl->AddLine(ImVec2(c.x - s, c.y), ImVec2(c.x - s * 0.3f, c.y), col, t);
        dl->AddLine(ImVec2(c.x + s * 0.3f, c.y), ImVec2(c.x + s, c.y), col, t);
        dl->AddLine(ImVec2(c.x, c.y - s), ImVec2(c.x, c.y - s * 0.3f), col, t);
        dl->AddLine(ImVec2(c.x, c.y + s * 0.3f), ImVec2(c.x, c.y + s), col, t);
        break;
    case 4:   // simulation
        DrawGlyphPlay(dl, c, s * 0.85f, col);
        break;
    case 5:   // competition: columns that climb
        dl->AddRectFilled(ImVec2(c.x - s, c.y + s * 0.1f), ImVec2(c.x - s * 0.45f, c.y + s), col, 1.0f);
        dl->AddRectFilled(ImVec2(c.x - s * 0.27f, c.y - s * 0.4f), ImVec2(c.x + s * 0.27f, c.y + s), col, 1.0f);
        dl->AddRectFilled(ImVec2(c.x + s * 0.45f, c.y - s), ImVec2(c.x + s, c.y + s), col, 1.0f);
        break;
    default:  // about: an i in a ring
        dl->AddCircle(c, s, col, 24, t);
        dl->AddCircleFilled(ImVec2(c.x, c.y - s * 0.45f), t * 0.75f, col, 8);
        dl->AddLine(ImVec2(c.x, c.y - s * 0.1f), ImVec2(c.x, c.y + s * 0.55f), col, t);
        break;
    }
}

static void DrawOptionsWindow()
{
    AppState& S = g_App;
    DrawSortPrompt();
    if (!S.showOptions) return;

    static const char* kSections[] = { "Appearance", "Files", "Editor", "Debugger", "Simulation", "Competition", "About" };
    static const int   kSectionCount = (int)(sizeof(kSections) / sizeof(kSections[0]));
    static int section = 0;
#ifdef CWEST_TEST_HOOKS
    // test builds only: CWEST_OPTSECTION=<n> opens on that section
    {
        static bool picked = false;
        if (!picked) { picked = true; if (const char* e = getenv("CWEST_OPTSECTION")) section = atoi(e); }
    }
#endif
    if (g_OptionsTab >= 1 && g_OptionsTab <= kSectionCount) section = g_OptionsTab - 1;
    g_OptionsTab = -1;

    ImGui::SetNextWindowSize(ImVec2(760 * g_Scale, 580 * g_Scale), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(600 * g_Scale, 340 * g_Scale), ImVec2(FLT_MAX, FLT_MAX));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    const bool shown = ImGui::Begin("Options", &S.showOptions, ImGuiWindowFlags_NoCollapse);
    ImGui::PopStyleVar();
    if (!shown) { ImGui::End(); return; }

    // ---- left rail --------------------------------------------------------
    const float railW = 172.0f * g_Scale;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, Hex(Col::Bg1));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10 * g_Scale, 14 * g_Scale));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 3 * g_Scale));
    ImGui::BeginChild("##optnav", ImVec2(railW, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float rowH = 34.0f * g_Scale;
        for (int i = 0; i < kSectionCount; i++)
        {
            const bool on = (section == i);
            ImGui::PushID(i);
            const BtnState b = BareButton("##sec", ImVec2(ImGui::GetContentRegionAvail().x, rowH));
            ImGui::PopID();
            if (on)             dl->AddRectFilled(b.mn, b.mx, HexU(Col::Accent, 0.16f), 8 * g_Scale);
            else if (b.hovered) dl->AddRectFilled(b.mn, b.mx, HexU(Col::Bg3, 0.75f), 8 * g_Scale);
            if (on)
                dl->AddRectFilled(ImVec2(b.mn.x, b.mn.y + 9 * g_Scale), ImVec2(b.mn.x + 3 * g_Scale, b.mx.y - 9 * g_Scale),
                                  HexU(Col::Accent), 1.5f * g_Scale);
            const float cy = (b.mn.y + b.mx.y) * 0.5f;
            OptRailIcon(dl, i, ImVec2(b.mn.x + 22 * g_Scale, cy), 6.0f * g_Scale,
                        HexU(on ? Col::Accent : Col::TextDim));
            dl->AddText(ImVec2(b.mn.x + 40 * g_Scale, cy - ImGui::GetTextLineHeight() * 0.5f),
                        HexU((on || b.hovered) ? Col::Text : Col::TextDim), kSections[i]);
            if (b.clicked) section = i;
        }

        // the shortcut that brings this window back, parked at the foot of the rail
        const char* hint = "Ctrl + ,  opens this";
        ImGui::PushFont(NULL, ImGui::GetFontSize() * 0.86f);
        const ImVec2 hs = ImGui::CalcTextSize(hint);
        const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
        if (ImGui::GetCursorScreenPos().y + hs.y * 2.0f < wp.y + ws.y)
            dl->AddText(ImVec2(wp.x + 14 * g_Scale, wp.y + ws.y - hs.y - 12 * g_Scale),
                        HexU(Col::TextDim, 0.7f), hint);
        ImGui::PopFont();

        dl->AddLine(ImVec2(wp.x + ws.x - 1, wp.y), ImVec2(wp.x + ws.x - 1, wp.y + ws.y), HexU(Col::Line));
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();

    // ---- the section --------------------------------------------------------
    ImGui::SameLine(0, 0);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, Hex(Col::Bg0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20 * g_Scale, 16 * g_Scale));
    ImGui::BeginChild("##optbody", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
#ifdef CWEST_TEST_HOOKS
    // test builds only: CWEST_OPTSCROLL=<pixels> holds the section scrolled there
    if (const char* sc = getenv("CWEST_OPTSCROLL")) ImGui::SetScrollY((float)atof(sc));
#endif
    ImGui::PushID(section);

    switch (section)
    {
    // ------------------------------------------------------------ appearance
    case 0:
    {
        OptSectionTitle("Appearance", "The theme and its colours, the arena, fonts, and which panels are on screen.");

        OptCard("THEME");
        {
            const float tileW = 116 * g_Scale, gapX = 10 * g_Scale;
            const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
            for (int i = 0; i < kThemeCount; i++)
            {
                if (ThemeTile(i, S.themeIndex == i, tileW)) g_OptThemeAction = i;
                if (i + 1 < kThemeCount && ImGui::GetItemRectMax().x + gapX + tileW <= right)
                    ImGui::SameLine(0, gapX);
            }
            if (S.themeIndex == kThemeCount)
            {
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(Hex(Col::TextDim), "Custom palette");
                ImGui::SameLine();
                if (ImGui::SmallButton("Reset to Midnight")) g_OptThemeAction = 0;
            }
        }
        OptCardEnd();

        OptCard("COLOURS");
        OptNote("Editing any colour switches the theme to Custom.");
        ImGui::Dummy(ImVec2(0, 2 * g_Scale));
        PaletteEditor();
        OptCardEnd();

        OptCard("GROUP COLOURS");
        {
            const float sw = ImGui::GetFrameHeight(), gap = 6 * g_Scale;
            OptRow("Palette",
                   "Groups made here take these in turn. A group read in from disk gets a colour "
                   "from its name instead. Either way it keeps it until you change it.",
                   5 * sw + 4 * gap);
            // each square placed outright, in one group: after OptRow, SameLine
            // would line the second square up with the label's top, not the first
            unsigned* pal[5] = { &S.groupPal0, &S.groupPal1, &S.groupPal2, &S.groupPal3, &S.groupPal4 };
            const ImVec2 at = ImGui::GetCursorScreenPos();
            ImGui::BeginGroup();
            for (int i = 0; i < 5; i++)
            {
                ImGui::SetCursorScreenPos(ImVec2(at.x + i * (sw + gap), at.y));
                ImGui::PushID(i);
                EditColour("##pal", pal[i], ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel);
                ImGui::PopID();
            }
            ImGui::EndGroup();

            if (OptAction("Default palette", "Reset",
                          "Back to the five colours the palette started with. Groups keep their colours."))
            {
                S.groupPal0 = 0xFF3B3B; S.groupPal1 = 0x2EDB4B; S.groupPal2 = 0x3D6BFF;
                S.groupPal3 = 0xFFD83A; S.groupPal4 = 0xD54BFF;
            }
            // asks first, in a dialog of its own: this replaces colours chosen by
            // hand, and there is no undo for it
            if (OptAction("Recolour every group", "Recolour all",
                          "Gives every group in the workspace the colour its name picks, as if it were "
                          "read in for the first time. Two-colour groups go back to one. "
                          "Colours you picked by hand are lost."))
                ImGui::OpenPopup("Recolour every group?");
            ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
            if (ImGui::BeginPopupModal("Recolour every group?", NULL, ImGuiWindowFlags_AlwaysAutoResize))
            {
                ImGui::Text("Give all %d group(s) the colour their name picks?", (int)S.players.size());
                ImGui::TextColored(Hex(Col::TextDim), "Colours picked by hand are replaced, and this cannot be undone.");
                ImGui::Dummy(ImVec2(0, 4 * g_Scale));
                if (ImGui::Button("Recolour all"))
                {
                    for (Player& pl : S.players)
                    {
                        pl.tint    = DefaultGroupTint(pl.name);
                        pl.tint2   = SlotTint(pl.tint, 1);
                        pl.twoTone = false;
                    }
                    S.status = "Recoloured " + std::to_string((int)S.players.size()) + " group(s) by their names";
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SameLine();
                if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
        }
        OptCardEnd();

        OptCard("ARENA");
        // part of the theme: changing either makes the palette Custom
        if (OptColour("Arena", &Col::ArenaCore,
                      "The cells nobody has written to yet. Part of the theme."))
            S.themeIndex = kThemeCount;
        if (OptColour("Arena lines", &Col::ArenaGrid,
                      "The lines between the cells once the arena is zoomed in. Part of the theme."))
            S.themeIndex = kThemeCount;
        OptSliderF("Grid line thickness", &S.arenaGridWidth, 0.0f, 3.0f, "%.1f x",
                   "The lines and the cells' rounded corners both scale with it and with the zoom. "
                   "Zooming in, they fade in from transparent rather than snapping on. "
                   "0 is no lines and square corners: one solid sheet.");
        OptToggle("Offsets along the edges", &S.arenaRulers,
                  "Row and column addresses pinned to the top and left of the arena.");
        OptCardEnd();

        OptCard("PANELS");
        OptToggle("Editor", &S.showEditor);
        OptToggle("Debug", &S.showArena);
        OptToggle("Competition", &S.showBoard);
        OptToggle("Timeline", &S.showTimeline);
        OptToggle("Survivor inspector", &S.showInspector);
        OptToggle("Inspector on the left of the arena", &S.inspectorLeft,
                  "The stack and shared columns always take the edge nearest the arena.");
        OptSliderF("Inspector width", &S.inspectorWidth, 240.0f, 900.0f, "%.0f px");
        OptToggle("Collapse groups to survivors only", &S.groupsCollapsed,
                  "The groups bar shrinks to a strip of 1 / 2 chips.");
        OptToggle("Windows can leave the main window", &S.popOutWindows,
                  "Drag a panel by its tab -- or Options, an inspector, any window -- past the edge of "
                  "the app and it becomes a window of its own on the desktop. Drag it back over the "
                  "app to put it back in.");
        if (OptAction("Panel layout", "Reset", "Puts every panel back into one tabbed group."))
            g_ResetLayout = true;
        OptCardEnd();

        OptCard("FONTS");
        OptRow("Interface font", NULL, 220 * g_Scale);
        FontPicker("##fontui", S.fontUIFile, sizeof(S.fontUIFile), "Rubik");
        OptRow("Code font", "The editor, the arena hex, the inspector and the timeline.", 220 * g_Scale);
        FontPicker("##fontmono", S.fontMonoFile, sizeof(S.fontMonoFile), "IBM Plex Mono");
        if (OptAction("Fonts folder", "Open", "Any .ttf or .otf file put in it can be picked above."))
        {
            const std::vector<std::string> dirs = FontDirs();
            if (!dirs.empty()) ShellExecuteA(NULL, "open", dirs[0].c_str(), NULL, NULL, SW_SHOWNORMAL);
        }
        OptSliderF("Panel text", &S.fontMonoSize, 9.0f, 26.0f, "%.0f px",
                   "The arena hex, the inspector and the timeline.");
        OptSliderF("Editor text", &S.fontEditorSize, 8.0f, 40.0f, "%.0f px",
                   "Also on Ctrl + and Ctrl -.");
        OptCardEnd();
        break;
    }

    // ----------------------------------------------------------------- files
    case 1:
    {
        OptSectionTitle("Files", "The workspace folder, folders of survivors, and how both are kept on disk.");

        OptCard("WORKSPACE");
        ImGui::PushStyleColor(ImGuiCol_Text, Hex(HasWorkspace() ? Col::Text : Col::TextDim));
        ImGui::TextWrapped("%s", HasWorkspace() ? WsRoot().c_str() : "No workspace open");
        ImGui::PopStyleColor();
        if (HasWorkspace())
            OptNote("%d group(s), %d folder(s), %d zombie(s). Everything is a file in this folder; "
                    "files added, removed or edited there from outside show up on their own.",
                    (int)S.players.size(), (int)S.folders.size(), (int)S.zombies.size());
        ImGui::Dummy(ImVec2(0, 2 * g_Scale));
        if (ImGui::Button("Open workspace...")) QueueWsOp(WsOp::PickWorkspace);
        ImGui::BeginDisabled(!HasWorkspace());
        ImGui::SameLine();
        if (ImGui::Button("Reveal")) RevealInExplorer(WsRoot());
        ImGui::SameLine();
        if (ImGui::Button("Read again")) ReconcileWorkspace();
        ImGui::SameLine();
        if (ImGui::Button("Save all")) SaveAll();
        ImGui::SameLine();
        if (ImGui::Button("Close")) QueueWsOp(WsOp::CloseWorkspace);
        ImGui::EndDisabled();
        g_OptRows = 1;
        OptToggle("Autosave", &S.autoSave,
                  "Edits are written to disk a moment after you stop typing. A survivor's machine "
                  "code is only rewritten once its source assembles cleanly. Off, a yellow dot on a "
                  "survivor marks unsaved changes (Ctrl+S saves).");
        ImGui::BeginDisabled(!HasWorkspace());
        if (OptAction("New group", "Create", "Two survivors from the template, in the selected folder."))
            QueueWsOp(WsOp::NewGroup, TargetFolder());
        if (OptAction("New zombie", "Create", "One file, in the selected folder. In every war, never scored."))
            QueueWsOp(WsOp::NewZombie, TargetFolder());
        ImGui::EndDisabled();
        OptCardEnd();

        OptCard("FOLDERS OF GROUPS");
        OptNote("A folder is a directory, the same one under survivors and under assembly, and "
                "folders go inside folders as deep as you like. Drag groups or folders onto a "
                "folder to move them in, or onto empty space to bring them to the top; Ctrl+X and "
                "Ctrl+V do the same. F2 renames, Delete deletes, Ctrl+A selects everything, and "
                "Ctrl+Z takes back whatever was done to the files -- a deletion, a move, a new name.");
        g_OptRows = 1;
        ImGui::BeginDisabled(!HasWorkspace());
        if (OptAction("New folder", "Create", "Inside the selected folder."))
            QueueWsOp(WsOp::NewFolder, TargetFolder());
        ImGui::EndDisabled();
        OptDivide();
        OptNote("To bring warriors in, paste them (Ctrl+V after copying them in Explorer), drop them "
                "on the window -- onto a folder to land them there -- or put them in the workspace's "
                "survivors or assembly folder yourself.");
        OptCardEnd();

        OptCard("FOLDER LAYOUT");
        {
            static const char* kSort[] = { "Ask", "Always sort" };
            OptSegmented("Warriors loose in a folder you open", &S.folderSortMode, kSort, 2,
                         "A workspace keeps them in assembly and survivors. Sorting moves them "
                         "there; nothing is moved without this.");
        }
        OptCardEnd();

        OptCard("KEEP BOTH FORMS IN STEP");
        OptToggle("Assemble  assembly/*.asm  into  survivors/", &S.folderAssemble);
        OptToggle("Disassemble  survivors/*  into  assembly/", &S.folderDisassemble);
        OptDivide();
        OptNote("Source wins: a binary is only rewritten from source that assembles cleanly, "
                "and source is only written for a binary that has none.");
        OptCardEnd();
        break;
    }

    // ---------------------------------------------------------------- editor
    case 2:
    {
        OptSectionTitle("Editor", "Source is assembled as you type -- there is nothing to press.");

        OptCard("SOURCE");
        OptToggle("Assembled bytes gutter", &S.showAsmGutter,
                  "The address and machine code of every line, down the left of the source.");
        OptToggle("Double-click a byte to re-read the code from it", &S.dblClickDisasm,
                  "Cuts the instruction that straddles that byte down to a db and decodes "
                  "everything after it afresh. This rewrites the source.");
        if (OptToggle("Uppercase disassembly", &S.asmUpperCase)) RelistAllSurvivors();
        {
            bool ws = S.editor.IsShowingWhitespaces();
            if (OptToggle("Show whitespace", &ws)) S.editor.SetShowWhitespaces(ws);
        }
        OptSliderF("Text size", &S.fontEditorSize, 8.0f, 40.0f, "%.0f px", "Also on Ctrl + and Ctrl -.");
        OptCardEnd();
        break;
    }

    // -------------------------------------------------------------- debugger
    case 3:
    {
        OptSectionTitle("Debugger", "What the inspector follows, where playback stops, and what the arena marks.");

        OptCard("MEMORY VIEWS");
        OptToggle("Stack follows SS",  &S.followSS);
        OptToggle("Shared follows ES", &S.followES);
        OptToggle("Code follows CS",   &S.followCS);
        OptDivide();
        OptNote("Each view decides for itself, and its heading in the survivor panel is the same "
                "switch. Off, a view stays on the block the survivor was given -- which is what "
                "you want once a warrior starts throwing its segment registers around.");
        OptCardEnd();

        OptCard("EDIT TOOL");
        OptToggle("Edit mode", &S.editMode,
                  "Double-click a byte in the arena, the stack or the shared page, or a register, "
                  "and type the new value right there -- Enter or clicking away keeps it, Esc drops "
                  "it. Double-click a flag to flip it. The war is played out again with the change "
                  "on the next move.");
        OptCardEnd();

        OptCard("BREAKPOINTS");
        ImGui::TextUnformatted("Byte patterns");
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##bp", "CD 20, F4, EB 00", S.breakPatterns, sizeof(S.breakPatterns));
        OptNote("Hex bytes, comma separated. Playback stops on the cycle whose instruction matches.");
        g_OptRows = 1;
        {
            static const char* kMatch[] = { "Contains them", "Starts with them" };
            int bmode = S.breakStartsWith ? 1 : 0;
            if (OptSegmented("The instruction", &bmode, kMatch, 2)) S.breakStartsWith = (bmode == 1);
        }
        OptToggle("Mark them on the timeline", &S.breakOnTimeline);
        OptCardEnd();

        OptCard("LOOKUP TABLE");
        OptNote("Expressions worked out for the inspected survivor as the war plays -- the same table "
                "is under its registers. One in brackets, like [BX+SI] or [ES:DI], is a pointer: the "
                "byte it points at is ringed in the arena, the stack, the shared page and the code. "
                "Anything else, like AX*2, is shown as a number.");
        ImGui::Dummy(ImVec2(0, 4 * g_Scale));
        {
            int wi = S.inspectWarrior;
            if (S.game.ready() && (wi < 0 || wi >= S.game.numWarriors())) wi = S.game.player().actingWarrior();
            DrawLookupTable(S.game, wi, 0);
        }
        g_OptRows = 1;
        OptToggle("Show the table under the registers", &S.lookOpen);
        OptToggle("Mark the pointers in the panels", &S.lookMarks,
                  "Their rings and tags. One pointer alone is switched off by the ring beside it in the table.");
        OptColour("Ring colour", &S.hlColor);
        OptCardEnd();

        OptCard("INSTRUCTIONS IN THE ARENA");
        OptToggle("Shade every second instruction", &S.arenaInsnBands,
                  "Around IP, back and forth through the survivor's own stretch of code, every "
                  "other instruction's bytes are shaded a little -- so where one instruction ends "
                  "and the next begins can be read straight off the arena. Counted from the start "
                  "of the survivor's code, so the pattern stays put as IP moves.");
        if (S.arenaInsnBands)
        {
            static const char* kWho[] = { "Inspected survivor", "Every live survivor" };
            OptSegmented("Around the IP of", &S.arenaInsnWho, kWho, 2);
            OptSliderI("Reach", &S.arenaInsnReach, 8, 512, "Bytes each way from IP, at most.");
        }
        OptCardEnd();
        break;
    }

    // ------------------------------------------------------------ simulation
    case 4:
    {
        OptSectionTitle("Simulation", "The war the Debug panel records, and how it is played back.");

        OptCard("WAR");
        {
            char note[200];
            snprintf(note, sizeof(note), "Resolved the way the reference does: a plain number is taken "
                     "as-is, anything else goes through Java's string hash. Currently %lld.",
                     (long long)SeedFromText(S.seedText));
            OptRow("Seed", note, 200 * g_Scale);
            ImGui::InputText("##seed", S.seedText, sizeof(S.seedText));
        }
        OptToggle("Advance the seed on every recompute", &S.advanceSeed,
                  "What the reference does between wars: the seed is bumped and written back, so "
                  "each run is a fresh fight rather than the same one again.");
        OptRow("Max rounds", NULL, 200 * g_Scale);
        ImGui::DragInt("##maxrounds", &S.maxRounds, 100.0f, 100, cw::War::MAX_ROUND);
        OptSliderI("Default zombie speed", &S.zombieSpeed, 1, 8,
                   "Only what a newly loaded zombie starts at -- each one carries its own speed, "
                   "set on its row in the groups bar.");
        if (OptAction("New war", "Recompute", "Plays the whole war out again from the seed.")) GameArm();
        OptCardEnd();

        OptCard("PLAYBACK");
        {
            char note[64];
            snprintf(note, sizeof(note), "%.0f rounds a second", RoundsPerSec());
            OptSliderF("Speed", &S.speedExp, 0.0f, 30.0f, "%.1f", note);
        }
        OptToggle("Stop on events", &S.game.stopOnEvents, "A death or a breakpoint pauses playback.");
        OptToggle("Play in reverse", &S.game.reverse);
        OptCardEnd();
        break;
    }

    // ----------------------------------------------------------- competition
    case 5:
    {
        OptSectionTitle("Competition", "The score graph, and how this machine appears in a shared tournament.");

        OptCard("TOURNAMENT");
        {
            char note[200];
            snprintf(note, sizeof(note), "The seed the first war is fought from; war k uses it + k. "
                     "Empty follows the Debug panel's seed. Currently %lld.",
                     (long long)SeedFromText(CompSeedText()));
            OptRow("Initial seed", note, 200 * g_Scale);
            char hint[96];
            snprintf(hint, sizeof(hint), "Debug's: %s", S.seedText);
            ImGui::InputTextWithHint("##compseedopt", hint, S.compSeedText, sizeof(S.compSeedText));
        }
        OptRow("Pairing seed", "Which groups are drawn into each battle, independent of the fight seed.",
               200 * g_Scale);
        ImGui::InputInt("##pairseed", &S.compPairSeed, 0, 0);
        OptToggle("Seed field on the toolbar", &S.compSeedInBar,
                  "Shown only while the panel is wide enough for it; the seed is always here.");
        OptToggle("Seed search on the toolbar", &S.compSeekTool,
                  "A tool that plays random wars between the groups you pick and keeps the seeds "
                  "of the ones the survivors you pick won -- so a game like that can be opened "
                  "in Debug.");
        OptCardEnd();

        OptCard("ENGINES");
        OptNote("C++ is this app's own engine on every core; Java is the CGX reference engine, "
                "playing the same battles.");
        g_OptRows = 1;
        if (OptToggle("Offer the Busy (C++) engine", &S.compAllowBusy,
                      "The C++ engine and the graphics card (gpu-engine) at the same time, each "
                      "playing half the battles.") && !S.compAllowBusy && S.compBackend == COMP_BOTH)
            S.compBackend = COMP_CPU;
        {
            // the hazard: a striped sign and the plain words
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImVec2 o = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x;
            const float s = 18.0f * g_Scale;
            const char* warn = "Fire hazard. Busy runs the processor and the graphics card flat out "
                               "together for as long as the tournament lasts. A laptop, a dusty "
                               "case or a weak cooler can overheat -- it can throttle, shut down or, "
                               "in the worst case, fry the computer. Watch the temperatures, and "
                               "don't leave it running unattended.";
            const float textW = w - s - 28 * g_Scale;
            const ImVec2 ts = ImGui::CalcTextSize(warn, NULL, false, textW);
            const float h = ImMax(ts.y, s) + 14 * g_Scale;
            dl->AddRectFilled(o, ImVec2(o.x + w, o.y + h), HexU(Col::Danger, 0.12f), 7 * g_Scale);
            dl->AddRect(o, ImVec2(o.x + w, o.y + h), HexU(Col::Danger, 0.55f), 7 * g_Scale, 0, 1.0f);
            const ImVec2 c(o.x + 8 * g_Scale + s * 0.5f, o.y + 7 * g_Scale + s * 0.5f);
            dl->AddTriangleFilled(ImVec2(c.x, c.y - s * 0.5f), ImVec2(c.x + s * 0.55f, c.y + s * 0.45f),
                                  ImVec2(c.x - s * 0.55f, c.y + s * 0.45f), HexU(Col::Warn));
            dl->AddTriangle(ImVec2(c.x, c.y - s * 0.5f), ImVec2(c.x + s * 0.55f, c.y + s * 0.45f),
                            ImVec2(c.x - s * 0.55f, c.y + s * 0.45f), HexU(0x000000, 0.8f), 1.2f);
            dl->AddLine(ImVec2(c.x, c.y - s * 0.18f), ImVec2(c.x, c.y + s * 0.16f), HexU(0x000000), 2.0f * g_Scale);
            dl->AddCircleFilled(ImVec2(c.x, c.y + s * 0.30f), 1.2f * g_Scale, HexU(0x000000));
            ImGui::SetCursorScreenPos(ImVec2(o.x + s + 16 * g_Scale, o.y + 7 * g_Scale));
            ImGui::PushTextWrapPos(ImGui::GetCursorPos().x + textW);      // window-local, like ImGui wants it
            ImGui::PushStyleColor(ImGuiCol_Text, Hex(S.compAllowBusy ? Col::Danger : Col::TextDim));
            ImGui::TextUnformatted(warn);
            ImGui::PopStyleColor();
            ImGui::PopTextWrapPos();
            ImGui::SetCursorScreenPos(ImVec2(o.x, o.y + h + 4 * g_Scale));
            ImGui::Dummy(ImVec2(0, 0));
        }
        OptCardEnd();

        OptCard("BAR GRAPH");
        OptToggle("Columns that climb", &S.compBarsUp,
                  "Flips the graph: columns rise from the floor and climb to the right, the "
                  "winner at the far end.");
        OptToggle("Names and scores on the bars", &S.compBarLabels,
                  "Written along a bar that lies down, and turned on its side on a column that "
                  "stands up. A bar too thin to carry a line of text shows them on hover instead.");
        OptToggle("Shadow under names on the bars", &S.compBarShadow,
                  "A one-pixel drop shadow in the opposite tone, so a name stays readable on a bright "
                  "bar as well as a dark one.");
        OptToggle("Fit the whole field", &S.compBarsFit,
                  "The bars share the whole panel between them, never thinner than 3 px, so a "
                  "field of hundreds is one picture.");
        OptCardEnd();

        OptCard("SHARED TOURNAMENTS");
        OptRow("This machine's name",
               "How it is listed on a host's board and named in a result file. Two machines "
               "with the same name get numbered by the host.", 200 * g_Scale);
        ImGui::InputText("##netname", S.compNetName, sizeof(S.compNetName));
        {
            static const char* kWho[] = { "Anyone", "Password", "Ask me" };
            OptSegmented("Who may join when you host", &S.compNetProtect, kWho, 3,
                         "Anyone with the address; whoever types the password -- every message is then "
                         "sealed with it, so the tunnel carries the tournament but cannot read it; or "
                         "whoever you accept on the Competition panel when they knock.");
            S.compNetProtect = ImClamp(S.compNetProtect, 0, 2);
            if (S.compNetProtect == NET_PASSWORD)
            {
                OptRow("Password", "Joiners type the same one next to the address. It never crosses the wire.",
                       200 * g_Scale);
                ImGui::InputTextWithHint("##hostpw", "password", S.compNetPassword, sizeof(S.compNetPassword),
                                         ImGuiInputTextFlags_Password);
            }
            if (NetServerUp())
            {
                OptDivide();
                OptNote("You are listening now: a change here counts from the next time you press Listen.");
            }
        }
        OptRow("Port",
               "The local port the tunnel hands joiners to -- this machine only, nothing to open in "
               "a firewall. Change it only if it is taken. (host:port joins a host on this same machine.)",
               200 * g_Scale);
        ImGui::InputInt("##netport", &S.compNetPort, 0, 0);
        S.compNetPort = ImClamp(S.compNetPort, 1, 65535);
        OptDivide();
        OptNote("A hosted tournament is cut into %d phases of the game index: the host plays "
                "phase 0 and each joiner gets one of its own, so up to %d machines can share "
                "a run.",
                kNetStride, kNetStride - 1);
        OptCardEnd();
        break;
    }

    // ----------------------------------------------------------------- about
    default:
    {
        OptSectionTitle("CWEST 8086", "Core Wars Editor, Simulator and Tournaments for the CodeGuru Xtreme 8086 arena.");

        OptCard("SHORTCUTS");
        {
            struct K { const char* k; const char* what; };
            static const K keys[] = {
                { "Ctrl+O",       "open a workspace" },
                { "Ctrl+N",       "new group" },
                { "Ctrl+S",       "save the open survivor" },
                { "Ctrl+Shift+S", "save everything" },
                { "Ctrl+,",       "these options" },
                { "Ctrl+Q",       "make the selection active / take it out" },
                { "F2",           "rename the selected group, folder or zombie" },
                { "Ctrl+A",       "select every row of the groups bar" },
                { "Ctrl+X / C / V", "cut / copy the selection's files, paste them into the selected folder" },
                { "Delete",       "delete the selection (to the Recycle Bin)" },
                { "Ctrl+Z / Y",   "undo / redo in the groups bar: deleting, moving, renaming, making, pasting" },
                { "F5",           "play or pause" },
                { "Ctrl+F5",      "new war (re-precompute)" },
                { "Shift+F5",     "rewind" },
                { "F11",          "forward one round" },
                { "Shift+F11",    "back one round" },
                { "F8",           "continue to the next event" },
                { "Alt",          "next encoding of the instruction on the cursor line" },
                { "Esc",          "clear the selection" },
            };
            if (ImGui::BeginTable("##keys", 2, ImGuiTableFlags_SizingFixedFit))
            {
                for (const K& k : keys)
                {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextColored(Hex(Col::Accent2), "%s", k.k);
                    ImGui::TableNextColumn();
                    ImGui::TextColored(Hex(Col::TextDim), "%s", k.what);
                }
                ImGui::EndTable();
            }
        }
        OptCardEnd();

        OptCard("MOUSE");
        OptNote("Groups bar: click opens and selects, Ctrl / Shift click multi-selects. A group's "
                "square is solid when it is active and an outline when it sits out -- click it (or "
                "hold the row) to switch. Right-click for colours, folders and runs against folders; "
                "with several rows selected it shows only what applies to all of them. Drag rows "
                "onto a folder to move them in.");
        g_OptRows = 1;
        OptDivide();
        OptNote("Arena and timeline: wheel zooms, drag pans, and the bar under the timeline is "
                "the viewport -- drag its ends to widen or narrow what you see.");
        OptDivide();
        OptNote("Edit mode: double-click a byte, a register or a flag to change it.");
        OptCardEnd();
        break;
    }
    }

    ImGui::PopID();
    ImGui::Dummy(ImVec2(0, 6 * g_Scale));
    ImGui::EndChild();
    ImGui::End();

    if (g_OptThemeAction >= 0)       SetTheme(g_OptThemeAction);
    else if (g_OptThemeAction == -1) ApplyTheme();
    g_OptThemeAction = -2;
}
