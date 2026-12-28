/* The editor's link (app_link.cpp) as another mod uses it, on the editor's own code with a small catalogue and a
 * stand-in SDK: the changes read, a preset merged over them, one applied instead of them, what the player staged kept,
 * tries, reports and resets, and a joined player's read-only editor refusing. Usage: link_test.exe <empty folder of its own> */
#include <stdio.h>
#include <string.h>
#include "../app_internal.h"
#include "hellforge_editor.h"

extern "C" const HfEditorApi* hf_editor_api(void);
static const HfEditorApi* const g_editor = hf_editor_api();

using namespace editorapp;

static int g_failures, g_saves, g_closes;
static HfSession g_now;
static std::map<uint32_t, double> g_game; /* what set_live put in the game, by offset; every base is 10 */
static void Check(bool ok, const char* what) { printf("%s %s\n", ok ? "  ok  " : "  FAIL", what); if (!ok) g_failures++; }

static void Log(HfMod*, const char*, ...) {}
static const char* ModId(HfMod*) { return "test"; }
static const char* Build(void) { return "1"; }
static void Session(HfMod*, HfSession* out) { *out = g_now; }
static uint32_t StatsSource(HfMod*) { return HF_STATS_HOST; }
static int Content(HfMod*, uint32_t, HfContent*) { return 0; }
static int SetLive(HfMod*, HfRef, const HfField* field, const HfValue* value, uint32_t)
{
    if (value != nullptr) g_game[field->offset] = value->number; else g_game.erase(field->offset);
    return HF_APPLIES_NOW;
}
static int GetLive(HfMod*, HfRef, const HfField* field, HfLiveValue* out)
{
    auto set = g_game.find(field->offset);
    out->now = HfValue{field->type, set != g_game.end() ? set->second : 10, 0};
    out->base = HfValue{field->type, 10, 0};
    out->mod = nullptr;
    return 1;
}

static std::string RowText(const char* key, int offset, const char* more = "]")
{
    return std::string("{\"label\":\"") + key + "\",\"cat\":\"weapons\",\"target\":\"Gun\",\"key\":\"" + key + "\",\"component\":\"TestSettings\",\"ref\":\"1\","
        "\"offset\":" + std::to_string(offset) + ",\"type\":\"f32\",\"min\":0,\"max\":1000,\"applies\":\"now\",\"link\":\"" + key + "\",\"hd2r\":[\"pw|gun|" + key + "\"" + more + "}";
}

/* A row no preset has a key for. */
static std::string Keyless(const char* key, int offset)
{
    std::string row = RowText(key, offset), list = std::string("\"pw|gun|") + key + "\"";
    return row.erase(row.find(list), list.size());
}

static std::string Preset(const char* fields) { return std::string("{\"format\":\"hd2r-editor-preset\",\"version\":1,\"name\":\"t\",\"fields\":[") + fields + "]}"; }

static int Ask(uint32_t what, const std::string& text, std::string* answer)
{
    uint32_t ticket = g_editor->ask(nullptr, what, text.data(), (uint32_t)text.size()), bytes = 0;
    if (ticket == 0 || g_editor->answer(ticket, nullptr, 0, &bytes) != 0) return -1; /* it waits for a frame */
    Tick();
    int state = g_editor->answer(ticket, nullptr, 0, &bytes);
    answer->assign(bytes + 1, '\0');
    g_editor->answer(ticket, &(*answer)[0], bytes + 1, &bytes);
    answer->resize(bytes);
    return g_editor->answer(ticket, nullptr, 0, &bytes) == 3 ? state : -1; /* fetched once */
}

static double Saved(const char* key) { double v; return localstats::Get("weapons", "Gun", key, &v) ? v : -1; }
static int Backups(const std::wstring& folder, const wchar_t* named = L"Backup 2")
{
    WIN32_FIND_DATAW found;
    HANDLE find = FindFirstFileW((folder + L"\\presets\\" + named + L"*.hd2rpreset.json").c_str(), &found);
    if (find == INVALID_HANDLE_VALUE) return 0;
    int n = 1;
    while (FindNextFileW(find, &found)) n++;
    FindClose(find);
    return n;
}

/* A frame of the open window on a 1920x1080 screen, the mouse at x, y (the bar is centred at the top). */
static void OpenFrame(float x, float y, bool down)
{
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1920, 1080);
    io.DeltaTime = 0.016f;
    io.AddMousePosEvent(x, y);
    io.AddMouseButtonEvent(0, down);
    ImGui::NewFrame();
    Frame(ImGui::GetBackgroundDrawList(), 1920, 1080, 0.016f);
    ImGui::EndFrame();
}

static void Click(float x, float y)
{
    OpenFrame(x, y, false);
    OpenFrame(x, y, false);
    OpenFrame(x, y, true);
    OpenFrame(x, y, false);
}

static void Wait(HfMod* mod, const HfEditorBar& bar) { for (int i = 0; i < 7; i++) { Sleep(100); g_editor->bar(mod, &bar); OpenFrame(5, 5, false); } }

static const char* const DONOR = "{\"key\":\"pw|gun|swap\",\"value\":{\"ref\":\"output\",\"id\":\"donor\"}}";
static std::string Resets(const char* fields, const char* keys)
{
    std::string text = Preset(fields);
    return text.substr(0, text.size() - 1) + ",\"reset\":[" + keys + "]}";
}

/* A report's counts, and why it left this key ("" when it did not). */
struct Report { int state = -1, applied = -1, reset = -1; size_t left = 0; std::map<std::string, std::string> why; };
static Report AskReport(uint32_t what, const std::string& preset)
{
    Report out;
    std::string answer, error;
    hfjson::Value root;
    out.state = Ask(what | HF_EDITOR_REPORT, preset, &answer);
    if (!hfjson::Parse(answer, &root, &error)) return out;
    out.applied = (int)root.GetNumber("applied", -1);
    out.reset = (int)root.GetNumber("reset", -1);
    if (const hfjson::Value* left = root.Find("left", hfjson::Value::Array))
        for (const hfjson::Value& one : left->items) { out.left++; out.why[one.GetString("key")] = one.GetString("why"); }
    return out;
}

/* From nothing saved and nothing staged. */
static void Clean()
{
    std::string answer;
    Ask(HF_EDITOR_REPLACE, Preset(""), &answer);
    Discard();
}

static void TestTry(const std::wstring& folder)
{
    Clean();
    std::string answer, before, staged;
    Ask(HF_EDITOR_MERGE, Preset("{\"key\":\"pw|gun|a\",\"value\":20},{\"key\":\"pw|gun|b\",\"value\":30}"), &answer);
    const Row* own = g_catalog.Entry("weapons", "Gun", "own");
    Stage(own, 44);
    StageReset(g_catalog.Entry("weapons", "Gun", "b"));
    Sleep(1100); /* a backup's name is its second: another one would show */
    int backups = Backups(folder), stagedBackups = Backups(folder, L"Backup staged "), saves = g_saves;
    uint32_t changes = g_editor->changes();
    auto game = g_game;
    g_toast.text = "the player's";
    std::string preset = Resets((std::string(DONOR) + ",{\"key\":\"pw|gun|b\",\"value\":31}").c_str(), "\"pw|gun|a\"");
    std::string tried, done;
    Check(Ask(HF_EDITOR_MERGE | HF_EDITOR_TRY, preset, &tried) == HF_EDITOR_DONE && tried == "2 fields, 1 back to default", "a try says what would come of it");
    Report replaced = AskReport(HF_EDITOR_REPLACE | HF_EDITOR_TRY, Preset("{\"key\":\"pw|gun|c\",\"value\":9}"));
    Check(replaced.applied == 1 && replaced.reset == 2, "and of a replace: the others back to default");
    Check(Saved("a") == 20 && Saved("b") == 30 && Saved("swap") == -1 && g_game == game && g_saves == saves && g_editor->changes() == changes, "nothing is applied or saved");
    Check(g_pending.size() == 2 && g_pending[own].value == 44 && !g_pending[own].reset && g_pending[g_catalog.Entry("weapons", "Gun", "b")].reset, "what is staged is as it was");
    Check(Backups(folder) == backups && Backups(folder, L"Backup staged ") == stagedBackups && g_toast.text == "the player's", "no backup, and no toast");
    Check(Ask(HF_EDITOR_MERGE, preset, &done) == HF_EDITOR_DONE && done == tried, "the merge itself says the same");
}

static void TestReport()
{
    Clean();
    Report all = AskReport(HF_EDITOR_MERGE, Preset((std::string(DONOR) + ",{\"key\":\"pw|gun|a\",\"value\":20},{\"key\":\"pw|gun|own\",\"value\":5},"
        "{\"key\":\"pw|gun|b\",\"value\":\"much\"},{\"key\":\"pw|gun|c\",\"value\":5000},{\"key\":\"en|bug|x\",\"value\":1},{\"key\":\"pw|gun|d\"},"
        "{\"key\":\"pw|gun|e\",\"value\":6},{\"key\":\"pw|gun|e2\",\"value\":7}").c_str()));
    Check(all.state == HF_EDITOR_DONE && all.applied == 3 && all.reset == 0 && all.left == 6, "a report counts what took and lists the rest");
    Check(all.why["en|bug|x"] == "no HellForge row yet" && all.why["pw|gun|own"].find("own round") != std::string::npos, "no row, and the own round of a swapped weapon");
    Check(all.why["pw|gun|b"] == "not a number" && !all.why["pw|gun|c"].empty() && !all.why["pw|gun|d"].empty() && !all.why["pw|gun|e2"].empty(), "refused, without a value, and one value twice");
    Check(Saved("swap") == 77 && Saved("a") == 20 && Saved("e") == 6 && Saved("own") == -1 && Saved("c") == -1, "as it says");
    Report other = AskReport(HF_EDITOR_REPLACE, Preset("{\"key\":\"pw|gun|a\",\"value\":20}"));
    Check(other.applied == 1 && other.reset == 2 && other.left == 0, "a replace counts what went back to default");
    std::string answer;
    Check(Ask(HF_EDITOR_MERGE | HF_EDITOR_REPORT, "{nonsense", &answer) == HF_EDITOR_REFUSED && answer.find("not JSON") != std::string::npos, "a refusal is still in words");
}

static void TestResets(const std::wstring& folder)
{
    Clean();
    std::string answer;
    Ask(HF_EDITOR_MERGE, Preset("{\"key\":\"pw|gun|a\",\"value\":20},{\"key\":\"pw|gun|b\",\"value\":30},{\"key\":\"pw|gun|own\",\"value\":8}"), &answer);
    Sleep(1100);
    int backups = Backups(folder);
    Report r = AskReport(HF_EDITOR_MERGE, Resets("{\"key\":\"pw|gun|b\",\"value\":31}", "\"pw|gun|a\",\"pw|gun|a\",\"pw|gun|b\",\"pw|gun|c\",\"no|such\",7"));
    Check(r.applied == 1 && r.reset == 1 && r.left == 0 && Saved("a") == -1 && g_game.count(0) == 0, "a reset goes back to default; one with nothing saved is no error");
    Check(Saved("b") == 31 && Saved("own") == 8, "a field wins over its reset, the rest stay");
    Check(Backups(folder) == std::min(backups + 1, 10), "one backup for both");
    r = AskReport(HF_EDITOR_MERGE, Resets(DONOR, "\"pw|gun|own\""));
    Check(r.reset == 1 && Saved("own") == -1 && Saved("swap") == 77, "a swap and its own round's reset");
    r = AskReport(HF_EDITOR_MERGE, Resets("{\"key\":\"pw|gun|own\",\"value\":9}", "\"pw|gun|swap\""));
    Check(r.applied == 1 && r.reset == 1 && r.left == 0 && Saved("own") == 9 && Saved("swap") == -1, "the swap's reset frees its own round's fields");
    r = AskReport(HF_EDITOR_REPLACE, Resets("{\"key\":\"pw|gun|own\",\"value\":9}", "\"pw|gun|own\""));
    Check(r.applied == 1 && r.reset == 1 && Saved("own") == 9, "a replace ignores the list");
}

static void TestStagedRead()
{
    Clean();
    std::string answer;
    Ask(HF_EDITOR_MERGE, Preset("{\"key\":\"pw|gun|a\",\"value\":20}"), &answer);
    Stage(g_catalog.Entry("weapons", "Gun", "c"), 66);
    StageReset(g_catalog.Entry("weapons", "Gun", "a"));
    Check(Ask(HF_EDITOR_READ_STAGED, "", &answer) == HF_EDITOR_DONE && answer.find("pw|gun|c") != std::string::npos && answer.find("66") != std::string::npos &&
        answer.find("pw|gun|a") == std::string::npos, "the staged values are read, not the saved ones");
    Check(g_pending.size() == 2, "and stay staged");
}

static void TestChanges()
{
    Clean();
    std::string answer;
    uint32_t at = g_editor->changes();
    auto moved = [&] { uint32_t was = at; at = g_editor->changes(); return at != was; };
    for (int i = 0; i < 20; i++) Tick();
    Stage(g_catalog.Entry("weapons", "Gun", "a"), 21);
    Check(!moved(), "changes stays over idle frames and a staged value");
    Apply();
    Check(moved(), "and moves on an apply");
    StageReset(g_catalog.Entry("weapons", "Gun", "a"));
    Apply();
    Check(moved(), "on a reset");
    Ask(HF_EDITOR_MERGE, Preset("{\"key\":\"pw|gun|perk\",\"value\":5}"), &answer);
    Check(g_choice[0] == 5 && moved(), "on an armor perk, which the editor keeps itself");
    Ask(HF_EDITOR_MERGE, Resets("", "\"pw|gun|perk\""), &answer);
    Check(g_choice[0] == -1 && moved(), "and on its reset");
    std::string error;
    localstats::Load(g_host.modsFolder, &error);
    Check(moved(), "on a reload");
}

static void TestThemeAndSound()
{
    struct { HfEditorTheme theme; uint32_t after; } room;
    memset(&room, 0xEE, sizeof room);
    room.theme.size = sizeof room.theme;
    g_uiScale = 1.25f;
    Check(g_editor->theme(&room.theme) == 1 && room.theme.scale == 1.25f && room.theme.panel == PANEL && room.theme.line == LINE_STRONG &&
        room.theme.gold == 0xFF2CC7FFu && room.theme.pending == PENDING && room.after == 0xEEEEEEEEu, "the theme, with the player's size");
    g_uiScale = 1;
    memset(&room, 0xEE, sizeof room);
    room.theme.size = sizeof room;
    Check(g_editor->theme(&room.theme) == 1 && room.theme.size == sizeof room && room.after == 0xEEEEEEEEu, "a newer mod's longer struct: the rest is left alone");
    memset(&room, 0xEE, sizeof room);
    room.theme.size = offsetof(HfEditorTheme, pending);
    Check(g_editor->theme(&room.theme) == 0 && room.theme.panel == 0xEEEEEEEEu && g_editor->theme(nullptr) == 0, "one too short is refused, untouched");
    for (uint32_t kind : {0u, 3u, 4u, 0xFFFFFFFFu}) g_editor->sound(kind);
    HfEditorApi older = *g_editor;
    older.size = offsetof(HfEditorApi, changes);
    Check(HF_EDITOR_HAS(g_editor, sound) && HF_EDITOR_HAS(&older, bar) && !HF_EDITOR_HAS(&older, changes), "a mod sees what an older editor lacks");
}

static void TestWrongAsks()
{
    bool refused = true;
    const uint32_t WRONG[] = {0, 5, 9, HF_EDITOR_READ | HF_EDITOR_TRY, HF_EDITOR_READ_STAGED | HF_EDITOR_REPORT, HF_EDITOR_MERGE | 0x800u, HF_EDITOR_READ | HF_EDITOR_ONE_BACKUP, HF_EDITOR_TRY, 0x80000002u};
    for (uint32_t what : WRONG)
        refused = refused && g_editor->ask(nullptr, what, "{}", 2) == 0;
    Check(refused, "unknown bits, and a flag on a read, are refused at once");
}

/* A 980 wide bar from 470 to 1450, y 10 to 56: NO ends at 1440 and is 120 wide, YES is left of it. */
static void TestBars()
{
    const float YES_X = 1250, NO_X = 1380, Y = 33;
    HfMod* one = (HfMod*)&g_failures;
    HfMod* two = (HfMod*)&g_saves;
    HfEditorBar bar = {sizeof bar, 1, "A request", "YES", "NO", 0}, other = bar;
    Check(g_editor->bar(one, &bar) == 0 && g_editor->bar(two, &other) == 0, "two mods ask, the window closed");
    Opened();
    Click(YES_X, Y);
    Check(g_editor->bar(one, &bar) == HF_EDITOR_OPEN, "a click as it comes up is not an answer");
    Wait(one, bar);
    Click(YES_X, Y);
    g_editor->bar(two, &other);
    Check(g_editor->bar(one, &bar) == (HF_EDITOR_OPEN | HF_EDITOR_YES) && g_editor->bar(two, &other) == HF_EDITOR_OPEN, "YES is the first mod's, not the second's");
    Check(g_editor->bar(one, &bar) == HF_EDITOR_OPEN, "and told once");
    Click(NO_X, Y);
    Check(g_editor->bar(one, &bar) == (HF_EDITOR_OPEN | HF_EDITOR_NO) && g_closes == 0, "NO, and the window stays open");
    g_editor->bar(one, nullptr);
    g_editor->bar(two, &other);
    Wait(two, other);
    other.flags = HF_EDITOR_YES_CLOSES;
    g_editor->bar(two, &other);
    Click(YES_X, Y);
    Check(g_editor->bar(two, &other) == (HF_EDITOR_OPEN | HF_EDITOR_YES) && g_closes == 1, "the next mod's turn, its YES closes the window");
    Sleep(1100);
    Click(YES_X, Y);
    Check(g_closes == 1, "a bar its mod stopped sending is gone");
    Closed();
}

/* A mod that asks and never fetches fills its own room, not another's. */
static void TestQueue()
{
    HfMod* busy = (HfMod*)&g_failures;
    uint32_t mine = g_editor->ask(nullptr, 1, "", 0), first = g_editor->ask(busy, 1, "", 0), bytes = 0;
    for (int i = 0; i < 7; i++) g_editor->ask(busy, 1, "", 0);
    Check(first != 0 && g_editor->ask(busy, 1, "", 0) == 0, "a mod's ninth waiting request is refused");
    Check(g_editor->answer(mine, nullptr, 0, &bytes) == HF_EDITOR_WAITING, "another mod's still waits");
    for (int i = 0; i < 9; i++) Tick();
    Check(g_editor->answer(mine, nullptr, 0, &bytes) == HF_EDITOR_DONE && g_editor->ask(busy, 1, "", 0) != 0, "answered: there is room again");
    Check(g_editor->answer(first, nullptr, 0, &bytes) == HF_EDITOR_UNKNOWN && g_editor->answer(mine, nullptr, 0, &bytes) == HF_EDITOR_DONE, "its own oldest answer made it");
    Tick();
}

/* How the newest backup is called in the list, "" none. */
static std::string NewestTitle()
{
    std::wstring newest;
    std::string title;
    for (const PresetFile& p : g_presets)
        if (hfjson::Wide(p.file).compare(0, 8, L"Backup 2") == 0 && hfjson::Wide(p.file) > newest) { newest = hfjson::Wide(p.file); title = p.name; }
    return title;
}

static std::string Titled(const char* title, const char* value)
{
    return std::string("{\"format\":\"hd2r-editor-preset\",\"version\":1,\"backup_name\":\"") + title + "\",\"fields\":[{\"key\":\"pw|gun|b\",\"value\":" + value + "}]}";
}

/* Names, and a mod that applies often. Backups are named by the second, so each new one waits for the next. */
static void TestBackupNames(const std::wstring& folder)
{
    std::string answer;
    Sleep(1100);
    int before = Backups(folder);
    Check(Ask(2, Titled("Before a long title that ends in an \xC3\xA9\xC3\xA9\xC3\xA9", "41"), &answer) == 1 && Backups(folder) == before + 1 &&
        NewestTitle() == "Before a long title that ends in an \xC3\xA9\xC3\xA9", "a backup has the mod's name, cut between characters");
    Sleep(1100);
    Check(Ask(2 | HF_EDITOR_ONE_BACKUP, Titled("Often", "42"), &answer) == 1 && Backups(folder) == before + 2, "the first of many has a backup");
    Sleep(1100);
    Check(Ask(2 | HF_EDITOR_ONE_BACKUP, Titled("Often", "43"), &answer) == 1 && Saved("b") == 43 && Backups(folder) == before + 2, "the next ones do not");
    Check(Ask(2, Titled("Often", "44"), &answer) == 1 && Backups(folder) == before + 3, "without the flag each has its own");
    Sleep(1100);
    Check(Ask(2, Titled("Same", "44"), &answer) == 1 && Ask(2, Titled("Same", "44"), &answer) == 1 && Backups(folder) == before + 4, "and nothing is kept twice");
}

/* A saved change without a preset key: the read names it, and a file does not hold it. */
static void TestLeftOut()
{
    std::string answer;
    Check(Ask(1, "", &answer) == 1 && answer.find("\"left_out\": []") != std::string::npos, "nothing is left out");
    Stage(g_catalog.Entry("weapons", "Gun", "nokey"), 5);
    Apply();
    Check(Ask(1, "", &answer) == 1 && answer.find("Gun" + std::string(SEP) + "nokey") != std::string::npos, "a change a preset cannot hold is named");
    int written;
    Check(PresetText("x", &written).find("left_out") == std::string::npos, "but not in a file");
    StageReset(g_catalog.Entry("weapons", "Gun", "nokey"));
    Apply();
}

/* Old backups of the editor's go; what is the player's stays, whatever its name. */
static void TestPruning(const std::wstring& folder)
{
    auto put = [&](const std::wstring& name, const char* mark) {
        hfjson::WriteAtomically(folder + L"\\presets\\" + name + L".hd2rpreset.json", std::string("{\"format\":\"hd2r-editor-preset\",\"version\":1,") + mark + "\"fields\":[]}");
    };
    auto there = [&](const std::wstring& name) { return GetFileAttributesW((folder + L"\\presets\\" + name + L".hd2rpreset.json").c_str()) != INVALID_FILE_ATTRIBUTES; };
    for (int i = 10; i < 30; i++) put(L"Backup 2020-01-01 0000" + std::to_wstring(i), "\"backup\":true,");
    put(L"Backup 2019-01-01 000000", "");
    put(L"Backup 2019-01-01 000000 mine", "\"backup\":true,");
    put(L"HellForge 2019-01-01 000000", "");
    Stage(g_catalog.Entry("weapons", "Gun", "c"), 5);
    std::string answer;
    Ask(2, Preset("{\"key\":\"pw|gun|b\",\"value\":35}"), &answer); /* the next one has something new to keep */
    Check(Ask(2, Preset("{\"key\":\"pw|gun|b\",\"value\":36}"), &answer) == 1 && !there(L"Backup 2020-01-01 000010") && there(L"Backup 2020-01-01 000029"), "the oldest backups go, the newest stay");
    Check(Backups(folder, L"Backup 2") <= 12, "ten or so are left");
    Check(there(L"Backup 2019-01-01 000000") && there(L"Backup 2019-01-01 000000 mine") && there(L"HellForge 2019-01-01 000000"),
        "one saved over, one renamed and an export are the player's: kept");
    Check(Backups(folder, L"Backup staged ") >= 1, "the staged ones are counted on their own");
}

int main(int argc, char** argv)
{
    std::string folder = argc > 1 ? argv[1] : ".", answer, error;
    std::wstring wide = hfjson::Wide(folder);
    hfjson::WriteAtomically(wide + L"\\editor-catalog.json", "{\"format\":2,\"build\":\"1\",\"schema\":\"s\",\"categories\":[{\"id\":\"weapons\",\"label\":\"Weapons\"}],\"files\":[\"w.json\"],\"hd2r\":{\"outputs\":{\"donor\":77}}}");
    hfjson::WriteAtomically(wide + L"\\w.json", "{\"format\":2,\"build\":\"1\",\"schema\":\"s\",\"objects\":[{\"id\":\"gun\",\"name\":\"Gun\",\"category\":\"weapons\",\"page\":[{\"title\":\"T\",\"key\":\"t\","
        "\"subs\":[{\"title\":\"S\",\"key\":\"s\",\"rows\":[" + RowText("a", 0) + "," + RowText("b", 4) + "," + RowText("c", 8) + "," + RowText("d", 12) + "," +
        /* two keys on one value; a projectile and its own round's row; an armor perk, which the editor keeps itself */
        RowText("e", 16, ",\"pw|gun|e2\"]") + "," + RowText("swap", 20, "],\"pick\":\"projectile\",\"hd2rKind\":\"projectile\"") + "," +
        RowText("own", 24, "],\"fires\":\"swap\"") + "," +
        Keyless("nokey", 32) + "," +
        RowText("perk", 28, "],\"choice\":\"armor\",\"hd2rKind\":\"passive\",\"options\":[{\"value\":-1,\"label\":\"Kit\"},{\"value\":5,\"label\":\"Five\"}]") +
        "]}]}]}]}");
    HfApi api{};
    api.size = sizeof api;
    api.log = Log; api.build_id = Build; api.mod_id = ModId; api.session = Session; api.stats_source = StatsSource;
    api.content = Content; api.set_live = SetLive; api.get_live = GetLive;
    g_now.role = HF_SESSION_SOLO;
    CreateDirectoryW((wide + L"\\mods").c_str(), nullptr);
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    Init(Host{&api, nullptr, folder, folder + "\\mods", [] { g_closes++; }, [](int) { g_saves++; }, [](bool) {}});
    AddModContent();
    ui::BuildFonts(1);
    unsigned char* pixels;
    int width, height;
    ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    Check(g_catalogOk && g_editor->size == sizeof(HfEditorApi), "the editor is up, with its API");

    Check(Ask(2, Preset("{\"key\":\"pw|gun|a\",\"value\":20},{\"key\":\"pw|gun|b\",\"value\":30}"), &answer) == 1, "a preset is applied");
    Check(g_game[0] == 20 && g_game[4] == 30 && Saved("a") == 20 && Saved("b") == 30 && g_saves == 1, "in the game, in Local Stats, and a save asked for");
    Check(Backups(wide) == 0, "nothing to back up the first time");
    Check(localstats::Save(folder + "\\mods", &error) && !localstats::Pending(), "it saves");
    Check(Ask(1, "", &answer) == 1 && answer.find("pw|gun|a") != std::string::npos && answer.find("pw|gun|b") != std::string::npos &&
        answer.find("pw|gun|c") == std::string::npos, "the changes are read back, and only those");

    const Row* c = g_catalog.Entry("weapons", "Gun", "c");
    const Row* b = g_catalog.Entry("weapons", "Gun", "b");
    Stage(c, 77);
    Stage(b, 78);
    Check(Ask(2, Preset("{\"key\":\"pw|gun|b\",\"value\":35}"), &answer) == 1 && Saved("a") == 20 && Saved("b") == 35, "a merge leaves the other changes alone");
    Check(g_pending.count(c) == 1 && g_pending[c].value == 77 && g_pending.count(b) == 0 && Saved("c") == -1, "what the player staged stays staged, but for the field merged");
    Check(Backups(wide) == 1, "the changes before it are kept as a backup");

    Check(Backups(wide, L"Backup staged ") == 1, "and what was staged as one of its own");

    Check(Ask(3, Preset("{\"key\":\"pw|gun|b\",\"value\":35},{\"key\":\"pw|gun|d\",\"value\":50}"), &answer) == 1, "a preset is applied instead of the changes");
    Check(Saved("a") == -1 && g_game.count(0) == 0 && Saved("b") == 35 && g_game[4] == 35 && Saved("d") == 50, "the others are back to default, the one it shares stays");

    Check(Ask(2, "{nonsense", &answer) == 2 && !answer.empty() && Saved("b") == 35, "a broken preset is refused, with why");
    Check(g_editor->ask(nullptr, 9, "", 0) == 0 && g_editor->ask(nullptr, 2, nullptr, 5) == 0, "a wrong ask is refused at once");
    TestWrongAsks();
    TestTry(wide);
    TestReport();
    TestResets(wide);
    TestStagedRead();
    TestChanges();
    TestThemeAndSound();
    Ask(3, Preset("{\"key\":\"pw|gun|b\",\"value\":35},{\"key\":\"pw|gun|d\",\"value\":50}"), &answer); /* something to back up */
    TestQueue();
    TestLeftOut();
    TestBackupNames(wide);
    TestPruning(wide);
    TestBars();
    g_now.role = HF_SESSION_JOINER;
    g_now.version++;
    Sleep(300); /* the session is read every quarter of a second */
    Check(Ask(3, Preset("{\"key\":\"pw|gun|a\",\"value\":99}"), &answer) == 2 && g_game.count(0) == 0, "read-only while joined to a host's stats");
    printf("%d failure(s)\n", g_failures);
    return g_failures != 0;
}
