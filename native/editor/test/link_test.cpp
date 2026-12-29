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

static int g_failures, g_saves;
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

/* A row HD2R Editor has no key for. */
static std::string Keyless(const char* key, int offset, const char* more = "]")
{
    std::string row = RowText(key, offset, more), list = std::string("\"pw|gun|") + key + "\"";
    return row.erase(row.find(list), list.size());
}

/* A row on the same bytes as the other ones made here. */
static std::string Page(std::string row, const char* most = "1000")
{
    size_t at = row.find("\"link\":\"") + 8;
    row.replace(at, row.find('"', at) - at, "same");
    return row.replace(row.find("\"max\":1000"), 10, std::string("\"max\":") + most);
}

static std::string EnemyPage()
{
    std::string row = Page(RowText("page0", 44));
    return row.replace(row.find("pw|gun|page0"), 12, "en|bug|page0");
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

static void TestResets()
{
    Clean();
    std::string answer;
    Ask(HF_EDITOR_MERGE, Preset("{\"key\":\"pw|gun|a\",\"value\":20},{\"key\":\"pw|gun|b\",\"value\":30},{\"key\":\"pw|gun|own\",\"value\":8}"), &answer);
    Report r = AskReport(HF_EDITOR_MERGE, Resets("{\"key\":\"pw|gun|b\",\"value\":31}", "\"pw|gun|a\",\"pw|gun|a\",\"pw|gun|b\",\"pw|gun|c\",\"no|such\",7"));
    Check(r.applied == 1 && r.reset == 1 && r.left == 0 && Saved("a") == -1 && g_game.count(0) == 0, "a reset goes back to default; one with nothing saved is no error");
    Check(Saved("b") == 31 && Saved("own") == 8, "a field wins over its reset, the rest stay");
    r = AskReport(HF_EDITOR_MERGE, Resets(DONOR, "\"pw|gun|own\""));
    Check(r.reset == 1 && Saved("own") == -1 && Saved("swap") == 77, "a swap and its own round's reset");
    r = AskReport(HF_EDITOR_MERGE, Resets("{\"key\":\"pw|gun|own\",\"value\":9}", "\"pw|gun|swap\""));
    Check(r.applied == 1 && r.reset == 1 && r.left == 0 && Saved("own") == 9 && Saved("swap") == -1, "the swap's reset frees its own round's fields");
    r = AskReport(HF_EDITOR_REPLACE, Resets("{\"key\":\"pw|gun|own\",\"value\":9}", "\"pw|gun|own\""));
    Check(r.applied == 1 && r.reset == 1 && Saved("own") == 9, "a replace ignores the list");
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

static void TestOlderEditor()
{
    HfEditorApi older = *g_editor;
    older.size = offsetof(HfEditorApi, changes);
    Check(HF_EDITOR_HAS(g_editor, changes) && HF_EDITOR_HAS(&older, answer) && !HF_EDITOR_HAS(&older, changes), "a mod sees what an older editor lacks");
}

static void TestWrongAsks()
{
    bool refused = true;
    const uint32_t WRONG[] = {0, 4, 9, HF_EDITOR_READ | HF_EDITOR_REPORT, HF_EDITOR_MERGE | 0x100u, HF_EDITOR_MERGE | 0x400u, HF_EDITOR_REPORT, 0x80000002u};
    for (uint32_t what : WRONG)
        refused = refused && g_editor->ask(nullptr, what, "{}", 2) == 0;
    Check(refused, "unknown bits, and a flag on a read, are refused at once");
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

/* A field HD2R Editor has no key for has HellForge's own. */
static void TestOwnKeys()
{
    Clean();
    std::string answer;
    Stage(g_catalog.Entry("weapons", "Gun", "nokey"), 5);
    Apply();
    Check(Ask(HF_EDITOR_READ, "", &answer) == 1 && answer.find("\"hf|weapons|Gun|nokey\"") != std::string::npos && answer.find("\"left_out\": []") != std::string::npos, "it is read under its own key");
    int written;
    Check(PresetText("x", &written).find("hf|weapons|Gun|nokey") != std::string::npos && written == 1, "and exported to a file");
    Report r = AskReport(HF_EDITOR_MERGE, Preset("{\"key\":\"hf|weapons|Gun|nokey\",\"value\":6},{\"key\":\"hf|weapons|Gun|gone\",\"value\":1}"));
    Check(r.applied == 1 && r.left == 1 && Saved("nokey") == 6 && r.why["hf|weapons|Gun|gone"] == "no HellForge row yet", "a merge sets it; one this editor lacks is told");
    r = AskReport(HF_EDITOR_MERGE, Resets("", "\"hf|weapons|Gun|nokey\""));
    Check(r.reset == 1 && Saved("nokey") == -1, "a reset takes it back");
    r = AskReport(HF_EDITOR_MERGE, Preset("{\"key\":\"hf|weapons|Gun|around\",\"value\":4},{\"key\":\"hf|weapons|Gun|zswap\",\"value\":77}"));
    Check(r.applied == 1 && Saved("zswap") == 77 && Saved("around") == -1 && r.why["hf|weapons|Gun|around"].find("own round") != std::string::npos, "a swap comes before its own round's fields");
    r = AskReport(HF_EDITOR_MERGE, Preset("{\"key\":\"hf|weapons|Gun|zswap\",\"value\":78}"));
    Check(r.applied == 0 && Saved("zswap") == 77 && r.why["hf|weapons|Gun|zswap"] == "not one this game has", "a projectile this game lacks is refused");
    r = AskReport(HF_EDITOR_REPLACE, Preset("{\"key\":\"pw|gun|a\",\"value\":20}"));
    Check(r.applied == 1 && r.reset == 1 && Saved("zswap") == -1, "a replace resets it");
    Clean();
}

/* The game went back to its own value by itself, with another one saved. */
static void TestGameDiffers()
{
    Clean();
    std::string answer;
    Ask(HF_EDITOR_MERGE, Preset("{\"key\":\"pw|gun|a\",\"value\":20}"), &answer);
    g_game.erase(0);
    Sleep(450); /* a value read from the game is kept for 400 ms */
    Report r = AskReport(HF_EDITOR_MERGE, Preset("{\"key\":\"pw|gun|a\",\"value\":10}"));
    Check(r.applied == 1 && Saved("a") == -1, "the game's own value replaces the saved one, though the game shows it already");
    Clean();
}

/* One value on several pages goes by one name, whichever page it was changed on. */
static void TestOneName()
{
    Clean();
    std::string answer, first;
    for (const char* page : {"page2", "page1", "page3", "page0"})
    {
        Stage(g_catalog.Entry("weapons", "Gun", page), 7);
        Apply();
        Check(Ask(HF_EDITOR_READ, "", &answer) == 1 && answer.find("\"pw|gun|page1\"") != std::string::npos && answer.find("page2\",") == std::string::npos && answer.find("\"en|") == std::string::npos &&
            answer.find("\"hf|") == std::string::npos && answer.find("\"left_out\": []") != std::string::npos, "a field's name is the same from each page");
        Clean();
    }
    Report r = AskReport(HF_EDITOR_MERGE, Preset("{\"key\":\"pw|gun|page1\",\"value\":5000}"));
    Check(r.applied == 1 && r.left == 0 && g_game[44] == 5000, "a value one of its pages allows is taken");
    r = AskReport(HF_EDITOR_MERGE, Resets("", "\"pw|gun|page2\""));
    Check(r.reset == 1 && g_game.count(44) == 0, "a reset takes any of its names");
    r = AskReport(HF_EDITOR_MERGE, Preset("{\"key\":\"pw|gun|page2\",\"value\":8}"));
    Check(r.applied == 1 && g_game[44] == 8, "and so does a field");
    r = AskReport(HF_EDITOR_MERGE, Preset("{\"key\":\"pw|gun|page1\",\"value\":-5}"));
    Check(r.applied == 0 && r.left == 1 && g_game[44] == 8, "one that no page allows is refused");
    Clean();
}

/* A saved value HD2R Editor has no name for: the read names it, and a file does not hold it. */
static void TestLeftOut()
{
    std::string answer;
    Check(Ask(1, "", &answer) == 1 && answer.find("\"left_out\": []") != std::string::npos, "nothing is left out");
    Stage(g_catalog.Entry("weapons", "Gun", "swap"), 5);
    Apply();
    Check(Ask(1, "", &answer) == 1 && answer.find("Gun" + std::string(SEP) + "swap") != std::string::npos, "a change a preset cannot hold is named");
    int written;
    Check(PresetText("x", &written).find("left_out") == std::string::npos, "but not in a file");
    StageReset(g_catalog.Entry("weapons", "Gun", "swap"));
    Apply();
}

int main(int argc, char** argv)
{
    std::string folder = argc > 1 ? argv[1] : ".", answer, error;
    std::wstring wide = hfjson::Wide(folder);
    hfjson::WriteAtomically(wide + L"\\editor-catalog.json", "{\"format\":2,\"build\":\"1\",\"schema\":\"s\",\"categories\":[{\"id\":\"weapons\",\"label\":\"Weapons\"}],\"files\":[\"w.json\"],\"references\":{\"projectile\":[{\"value\":77,\"label\":\"Donor\"}]},\"hd2r\":{\"outputs\":{\"donor\":77}}}");
    hfjson::WriteAtomically(wide + L"\\w.json", "{\"format\":2,\"build\":\"1\",\"schema\":\"s\",\"objects\":[{\"id\":\"gun\",\"name\":\"Gun\",\"category\":\"weapons\",\"page\":[{\"title\":\"T\",\"key\":\"t\","
        "\"subs\":[{\"title\":\"S\",\"key\":\"s\",\"rows\":[" + RowText("a", 0) + "," + RowText("b", 4) + "," + RowText("c", 8) + "," + RowText("d", 12) + "," +
        /* two keys on one value; a projectile and its own round's row; an armor perk, which the editor keeps itself */
        RowText("e", 16, ",\"pw|gun|e2\"]") + "," + RowText("swap", 20, "],\"pick\":\"projectile\",\"hd2rKind\":\"projectile\"") + "," +
        RowText("own", 24, "],\"fires\":\"swap\"") + "," +
        Keyless("nokey", 32) + "," + Keyless("zswap", 36, "],\"pick\":\"projectile\"") + "," + Keyless("around", 40, "],\"fires\":\"zswap\"") + "," +
        /* one value on four pages: one without a key of HD2R Editor's and with a wider range, one an enemy's */
        Page(RowText("page2", 44)) + "," + Page(RowText("page1", 44)) + "," + Page(Keyless("page3", 44), "9000") + "," + EnemyPage() + "," +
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
    Init(Host{&api, nullptr, folder, folder + "\\mods", [] {}, [](int) { g_saves++; }, [](bool) {}});
    AddModContent();
    ui::BuildFonts(1);
    unsigned char* pixels;
    int width, height;
    ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    Check(g_catalogOk && g_editor->size == sizeof(HfEditorApi), "the editor is up, with its API");

    Check(Ask(2, Preset("{\"key\":\"pw|gun|a\",\"value\":20},{\"key\":\"pw|gun|b\",\"value\":30}"), &answer) == 1, "a preset is applied");
    Check(g_game[0] == 20 && g_game[4] == 30 && Saved("a") == 20 && Saved("b") == 30 && g_saves == 1, "in the game, in Local Stats, and a save asked for");
    Check(localstats::Save(folder + "\\mods", &error) && !localstats::Pending(), "it saves");
    Check(Ask(1, "", &answer) == 1 && answer.find("pw|gun|a") != std::string::npos && answer.find("pw|gun|b") != std::string::npos &&
        answer.find("pw|gun|c") == std::string::npos, "the changes are read back, and only those");

    const Row* c = g_catalog.Entry("weapons", "Gun", "c");
    const Row* b = g_catalog.Entry("weapons", "Gun", "b");
    Stage(c, 77);
    Stage(b, 78);
    Check(Ask(2, Preset("{\"key\":\"pw|gun|b\",\"value\":35}"), &answer) == 1 && Saved("a") == 20 && Saved("b") == 35, "a merge leaves the other changes alone");
    Check(g_pending.count(c) == 1 && g_pending[c].value == 77 && g_pending.count(b) == 0 && Saved("c") == -1, "what the player staged stays staged, but for the field merged");

    Check(Ask(3, Preset("{\"key\":\"pw|gun|b\",\"value\":35},{\"key\":\"pw|gun|d\",\"value\":50}"), &answer) == 1, "a preset is applied instead of the changes");
    Check(Saved("a") == -1 && g_game.count(0) == 0 && Saved("b") == 35 && g_game[4] == 35 && Saved("d") == 50, "the others are back to default, the one it shares stays");

    Check(Ask(2, "{nonsense", &answer) == 2 && !answer.empty() && Saved("b") == 35, "a broken preset is refused, with why");
    Check(g_editor->ask(nullptr, 9, "", 0) == 0 && g_editor->ask(nullptr, 2, nullptr, 5) == 0, "a wrong ask is refused at once");
    TestWrongAsks();
    TestReport();
    TestResets();
    TestChanges();
    TestOlderEditor();
    Ask(3, Preset("{\"key\":\"pw|gun|b\",\"value\":35},{\"key\":\"pw|gun|d\",\"value\":50}"), &answer);
    TestQueue();
    TestOwnKeys();
    TestOneName();
    TestGameDiffers();
    TestLeftOut();
    g_now.role = HF_SESSION_JOINER;
    g_now.version++;
    Sleep(300); /* the session is read every quarter of a second */
    Check(Ask(3, Preset("{\"key\":\"pw|gun|a\",\"value\":99}"), &answer) == 2 && g_game.count(0) == 0, "read-only while joined to a host's stats");
    printf("%d failure(s)\n", g_failures);
    return g_failures != 0;
}
