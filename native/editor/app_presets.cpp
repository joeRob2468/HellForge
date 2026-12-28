/* The editor's window (app_internal.h): HD2R Editor presets, imported and exported, and the PRESETS view. */
#include <math.h>
#include <stdio.h>
#include <algorithm>
#include "app_internal.h"

namespace editorapp
{
/* ---- presets (HD2R Editor's .hd2rpreset.json, in the editor's presets folder) ----
 * A preset is {format "hd2r-editor-preset", version 1, name, editor, runtime, created, fields [{key, value, label}]}:
 * each key is an HD2R Editor row key, which the catalogue gives to the rows on the same bytes (mappings/hd2r-keys.json).
 * Importing stages every field HellForge has a row for (APPLY writes them, DISCARD drops them): projectile swaps
 * first, then the rest, leaving out a weapon's own round while the preset swaps it (as HD2R Editor does). Keys with no
 * row yet (enemies, vehicle zones...) are skipped and counted. Exporting writes the changes saved in Local Stats (and
 * the armor perks the editor keeps) as a preset HD2R Editor reads; SAVE OVER writes them into a preset already there
 * (its name kept), after a second click, as HD2R Editor's SAVE OVER asked "OVERWRITE PRESET?". */
std::vector<PresetFile> g_presets;
int g_preset;
static struct { bool shown = false; std::string name, text; ImU32 colour = TEXT; } g_presetResult;

static std::wstring PresetFolder() { return hfjson::Wide(g_host.modFolder) + L"\\presets"; }
static std::wstring PresetWriteFolder()
{
    std::wstring sandbox = localstats::SandboxFolder();
    return sandbox.empty() ? PresetFolder() : sandbox + L"\\presets";
}

std::string Narrow(const std::wstring& text)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), &out[0], n, nullptr, nullptr);
    return out;
}

/* A preset file's name, editor, runtime and number of fields, or why it cannot be imported (p.error). */
static void ReadPreset(PresetFile& p, const WIN32_FIND_DATAW& found)
{
    std::string text, error;
    hfjson::Value root;
    if (found.nFileSizeHigh || found.nFileSizeLow > (16u << 20)) { p.error = "larger than 16 MB"; return; }
    if (!hfjson::ReadFile(p.path, &text)) { p.error = "cannot be read"; return; }
    if (text.size() >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) text.erase(0, 3);
    if (!hfjson::Parse(text, &root, &error)) p.error = "not JSON: " + error;
    else if (root.GetString("format") != "hd2r-editor-preset") p.error = "not an HD2R Editor preset";
    else if (root.GetNumber("version", 0) > 1) p.error = "a newer preset format";
    else
    {
        p.name = root.GetString("name", p.file);
        p.editor = root.GetString("editor");
        p.runtime = root.GetString("runtime");
        const hfjson::Value* fields = root.Find("fields", hfjson::Value::Array);
        p.fields = fields != nullptr ? (int)fields->items.size() : 0;
    }
}

static void ScanPresetFolder(const std::wstring& folder)
{
    WIN32_FIND_DATAW found;
    HANDLE find = FindFirstFileW((folder + L"\\*.json").c_str(), &found);
    if (find == INVALID_HANDLE_VALUE) return;
    do
    {
        PresetFile p;
        p.path = folder + L"\\" + found.cFileName;
        p.file = Narrow(found.cFileName);
        ReadPreset(p, found);
        /* a preset exported this (sandboxed) session replaces the saved one of its name */
        auto same = std::find_if(g_presets.begin(), g_presets.end(), [&](const PresetFile& q) { return q.file == p.file; });
        if (same != g_presets.end()) *same = p; else g_presets.push_back(p);
    } while (FindNextFileW(find, &found));
    FindClose(find);
}

void ScanPresets()
{
    std::wstring folder = PresetFolder(), written = PresetWriteFolder();
    CreateDirectoryW(written.c_str(), nullptr);
    g_presets.clear();
    ScanPresetFolder(folder);
    if (written != folder) ScanPresetFolder(written);
    std::sort(g_presets.begin(), g_presets.end(), [](const PresetFile& a, const PresetFile& b) { return a.file < b.file; });
    g_preset = std::clamp(g_preset, 0, std::max(0, (int)g_presets.size() - 1));
}

/* Reticle styles (WeaponDataComponentData crosshair_type): none (the damage indicator only) and the assault rifle's. */
constexpr double RETICLE_OFF = 3, RETICLE_ON = 4;

/* HD2R's reticle flag over the style number: off is 3 (damage indicator only), on the weapon's own style, or the
 * assault rifle's (4) where the game's own is off */
static bool PresetReticle(const Row* row, const hfjson::Value& v, double* out, std::string* why)
{
    RowView view = ViewOf(row, false);
    double own = view.hasBase ? view.base : view.value;
    return Valid(row, !v.boolean ? RETICLE_OFF : own != RETICLE_OFF && row->OptionOf(own) ? own : RETICLE_ON, out, why);
}

/* a pod slot's pickup ({ref: pickup, id} or "empty") or a name (a mounted weapon's id, a charge weapon whose
 * overcharge explosion it takes): the option it names */
static bool PresetNamed(const Row::Hd2rAs& as, const hfjson::Value& v, double* out, std::string* why)
{
    std::string id = v.kind == hfjson::Value::String ? v.Str() :
        as.kind == "pickup" && v.kind == hfjson::Value::Object && v.GetString("ref") == "pickup" ? v.GetString("id") : "";
    auto found = as.names.find(id);
    if (found == as.names.end()) { *why = id.empty() ? "not a value of this kind" : "'" + id + "' is not one HellForge offers here"; return false; }
    *out = found->second;
    return true;
}

/* A flag (1 or 0), a number, or one of the key's value names as its number, or false with *why. */
static bool NamedValue(const Row::Hd2rAs& as, const hfjson::Value& x, double* n, std::string* why)
{
    if (x.kind == hfjson::Value::Bool) { *n = x.boolean ? 1 : 0; return true; }
    if (x.kind == hfjson::Value::Number) { *n = x.AsNumber(); return true; }
    if (x.kind == hfjson::Value::String)
    {
        auto found = as.names.find(x.Str());
        if (found != as.names.end()) { *n = found->second; return true; }
        *why = "'" + x.Str() + "' is not a value HellForge knows here"; return false;
    }
    *why = "not a value of this kind"; return false;
}

/* A flag, a named value or a slot list's entry as the row's number, or false with *why. */
static bool PresetStructured(const Row* row, const Row::Hd2rAs& as, const hfjson::Value& v, double* out, std::string* why)
{
    if (as.kind == "reticle" && v.kind == hfjson::Value::Bool) return PresetReticle(row, v, out, why);
    if (as.kind == "pickup" || as.kind == "named") return PresetNamed(as, v, out, why);
    double n = 0;
    if (as.kind == "slots")
    {
        if (v.kind != hfjson::Value::Array) { *why = "not a list"; return false; }
        if (as.slot < (int)v.items.size() && !NamedValue(as, v.items[as.slot], &n, why)) return false; /* past the list: an empty slot */
    }
    else if (!NamedValue(as, v, &n, why)) return false;
    return Valid(row, n, out, why);
}

/* A preset's {ref: expect, ...} object. */
static bool IsRef(const hfjson::Value& v, const char* expect) { return v.kind == hfjson::Value::Object && v.GetString("ref") == expect; }

static bool PresetPassive(const Row* row, const hfjson::Value& v, double* out, std::string* why)
{
    if (v.kind == hfjson::Value::String && (v.Str() == "kit" || v.Str() == "none")) { *out = -1; return true; }
    if (v.kind == hfjson::Value::Number && row->OptionOf(v.AsNumber())) { *out = v.AsNumber(); return true; }
    *why = "not a passive HellForge can give"; return false;
}

static bool PresetStatus(const hfjson::Value& v, double* out, std::string* why)
{
    if (v.kind != hfjson::Value::String) { *why = "not a status id"; return false; }
    if (v.Str() == "none") { *out = 0; return true; }
    auto s = g_catalog.hd2rStatuses.find(v.Str());
    if (s == g_catalog.hd2rStatuses.end() || !g_catalog.Reference("status", s->second)) { *why = "status " + v.Str() + " is not one a damage type can apply"; return false; }
    *out = s->second; return true;
}

static bool PresetExplosion(const Row* row, const hfjson::Value& v, double* out, std::string* why)
{
    if (IsRef(v, "none")) { *out = 0; return true; }
    auto e = IsRef(v, "explosion") ? g_catalog.hd2rExplosions.find(v.GetString("id")) : g_catalog.hd2rExplosions.end();
    if (e == g_catalog.hd2rExplosions.end()) { *why = "not a catalogued explosion"; return false; }
    if (std::find(row->exclude.begin(), row->exclude.end(), e->second) != row->exclude.end()) { *why = "an explosion this slot does not offer"; return false; }
    *out = e->second; return true;
}

static bool PresetProjectile(const hfjson::Value& v, double* out, std::string* why)
{
    auto o = IsRef(v, "output") ? g_catalog.hd2rOutputs.find(v.GetString("id")) : g_catalog.hd2rOutputs.end();
    if (o == g_catalog.hd2rOutputs.end()) { *why = "not a projectile donor HellForge knows"; return false; }
    *out = o->second; return true;
}

/* A preset's stored value as the row's number (Local Stats's and the picker's), or false with *why. */
static bool PresetValue(const Row* row, const std::string& key, const hfjson::Value& v, double* out, std::string* why)
{
    if (auto as = row->hd2rAs.find(key); as != row->hd2rAs.end()) return PresetStructured(row, as->second, v, out, why);
    const std::string& kind = row->hd2rKind;
    if (kind == "passive") return PresetPassive(row, v, out, why);
    if (kind == "status") return PresetStatus(v, out, why);
    if (kind == "explosion") return PresetExplosion(row, v, out, why);
    if (kind == "projectile") return PresetProjectile(v, out, why);
    if (kind == "uses" && v.kind == hfjson::Value::String && v.Str() == "unlimited")
    {
        if (!row->unlimited) { *why = "unlimited uses are not offered here"; return false; }
        *out = 4294967295.0; return true;
    }
    if (v.kind != hfjson::Value::Number) { *why = "not a number"; return false; }
    return Valid(row, v.AsNumber(), out, why);
}

static bool FieldsByKey(const hfjson::Value& root, std::map<std::string, const hfjson::Value*>* byKey)
{
    const hfjson::Value* fields = root.Find("fields", hfjson::Value::Array);
    if (fields == nullptr) return false;
    for (const hfjson::Value& f : fields->items)
        if (f.kind == hfjson::Value::Object && !f.GetString("key").empty()) if (const hfjson::Value* v = f.Find("value")) (*byKey)[f.GetString("key")] = v;
    return true;
}

/* A preset's fields by key (a key twice: the last value, as HD2R Editor does), into the file read into root; false
 * (said in a toast) when there are none to read. */
static bool PresetFields(const PresetFile& p, hfjson::Value* root, std::map<std::string, const hfjson::Value*>* byKey)
{
    std::string text, error;
    if (!p.error.empty() || !hfjson::ReadFile(p.path, &text)) { Toast("The preset cannot be read", ERROR_); return false; }
    if (text.size() >= 3 && (unsigned char)text[0] == 0xEF) text.erase(0, 3);
    if (!hfjson::Parse(text, root, &error)) { Toast("The preset is not JSON: " + error, ERROR_); return false; }
    if (!FieldsByKey(*root, byKey)) { Toast("The preset has no fields", ERROR_); return false; }
    return true;
}

/* What an import did: values staged, left out (for a weapon's own round while the preset swaps it), refused (the first
 * refusal's reason) and skipped (keys with no row yet, by family), the rows staged, and each key's own outcome. */
struct ImportCount
{
    int staged = 0, locked = 0, refused = 0;
    std::map<std::string, int> skipped;
    std::string firstWhy;
    std::set<const Row*> done;
    std::set<std::string> applied;
    std::map<std::string, std::string> left; /* why; a slot list's key may be in applied too, for its other slots */
};

/* The preset's value for one of its key's rows; counted: the key's value was counted already (a slot list stages several
 * rows: one value of the preset). */
static void ImportRow(const Row* row, const std::string& key, const hfjson::Value& stored, int pass, ImportCount& count, bool& counted)
{
    double value;
    std::string why;
    if (!PresetValue(row, key, stored, &value, &why))
    {
        if (!counted) count.refused++;
        counted = true;
        count.left.emplace(key, why);
        if (count.firstWhy.empty()) count.firstWhy = row->object->name + SEP + row->label + ": " + why;
        return;
    }
    if (std::string lock = pass == 1 ? LockOf(row) : ""; !lock.empty())
    {
        if (!counted) count.locked++;
        counted = true;
        count.left.emplace(key, lock);
        return;
    }
    count.done.insert(row);
    Stage(row, value);
    if (IsApLabel(row) && value != 0 && ViewOf(row).value != value) count.left.emplace(key, "every trait slot holds a trait");
    else count.applied.insert(key);
    if (!counted) count.staged++;
    counted = true;
}

/* A preset key's value onto its rows, those of this pass (0 the projectile swaps, 1 the rest). */
static void ImportKey(const std::string& key, const hfjson::Value& stored, int pass, ImportCount& count)
{
    auto range = g_catalog.byHd2r.equal_range(key);
    if (range.first == range.second)
    {
        if (pass == 0) count.skipped[key.substr(0, key.find('|'))]++;
        count.left.emplace(key, "no HellForge row yet");
        return;
    }
    bool counted = false; /* a slot list stages several rows: one value of the preset */
    bool plain = false;   /* a number's key: its first row only (the page it belongs to, not a shared one) */
    for (auto it = range.first; it != range.second; ++it)
    {
        const Row* row = it->second;
        if (!row->hd2rAs.count(key)) { if (plain) continue; plain = true; }
        if ((row->hd2rKind == "projectile" && row->fires.empty()) != (pass == 0) || count.done.count(row)) continue;
        ImportRow(row, key, stored, pass, count, counted);
    }
}

/* The keys skipped (no HellForge row yet), by family ("enemies 12, vehicles 3"); *skip how many. */
static std::string SkippedFamilies(const std::map<std::string, int>& skipped, int* skip)
{
    static const std::map<std::string, std::string> names = {{"en", "enemies"}, {"ve", "vehicles"}, {"mi", "missions"}, {"mo", "missions"},
        {"mt", "missions"}, {"hd", "Helldiver"}, {"pw", "weapons"}, {"sp", "support weapons"}, {"st", "stratagems"}, {"th", "throwables"},
        {"sb", "backpacks"}, {"bo", "boosters"}, {"ex", "explosions"}, {"me", "melee"}, {"rs", "resupply"}, {"ap", "armor perks"},
        {"se", "status effects"}, {"ar", "armor"}, {"ed", "spawning"}, {"dm", "destruction"}, {"eo", "spawning"}};
    std::string families;
    *skip = 0;
    for (auto& s : skipped)
    {
        auto name = names.find(s.first);
        *skip += s.second;
        families += (families.empty() ? "" : ", ") + (name != names.end() ? name->second : s.first) + " " + std::to_string(s.second);
    }
    return families;
}

/* Every field staged; what came of it, in words. */
static std::string StageAll(const std::map<std::string, const hfjson::Value*>& byKey, ImportCount& count)
{
    for (int pass = 0; pass < 2; pass++) /* the projectile swaps first: they decide which round's rows apply */
        for (auto& e : byKey) ImportKey(e.first, *e.second, pass, count);
    int skip;
    std::string families = SkippedFamilies(count.skipped, &skip);
    return (skip ? ", " + std::to_string(skip) + " with no HellForge row yet (" + families + ")" : "") +
        (count.locked ? ", " + std::to_string(count.locked) + " for a weapon's own round while the preset swaps it" : "") +
        (count.refused ? ", " + std::to_string(count.refused) + " refused (" + count.firstWhy + (count.refused > 1 ? ", ..." : "") + ")" : "");
}

void ImportPreset(const PresetFile& p)
{
    if (RefuseLocked()) return;
    hfjson::Value root;
    std::map<std::string, const hfjson::Value*> byKey;
    if (!PresetFields(p, &root, &byKey)) return;
    ImportCount count;
    std::string rest = StageAll(byKey, count);
    g_presetResult.shown = true;
    g_presetResult.name = root.GetString("name", p.file);
    g_presetResult.text = std::to_string(count.staged) + " staged (APPLY writes them)" + rest;
    g_presetResult.colour = count.staged ? OK : PENDING;
    g_host.api->log(g_host.mod, "editor: preset %s: %s", g_presetResult.name.c_str(), g_presetResult.text.c_str());
    Sound(count.staged ? sounds::APPLY : sounds::ERROR_);
    Toast(std::to_string(count.staged) + " preset value" + (count.staged == 1 ? "" : "s") + " staged from " + g_presetResult.name, count.staged ? OK : PENDING);
}

/* The keys a preset names but gives no value: FieldsByKey passes over them. */
static void NoteValueless(const hfjson::Value& root, const std::map<std::string, const hfjson::Value*>& byKey, std::map<std::string, std::string>* left)
{
    const hfjson::Value* fields = root.Find("fields", hfjson::Value::Array);
    if (fields == nullptr) return;
    for (const hfjson::Value& f : fields->items)
        if (std::string key = f.GetString("key"); !key.empty() && !byKey.count(key)) left->emplace(key, "it has no value");
}

/* The keys under "reset", but for those with a field: the field wins. */
static std::set<std::string> ResetKeys(const hfjson::Value& root, const std::map<std::string, const hfjson::Value*>& byKey)
{
    std::set<std::string> keys;
    if (const hfjson::Value* reset = root.Find("reset", hfjson::Value::Array))
        for (const hfjson::Value& key : reset->items)
            if (key.kind == hfjson::Value::String && !byKey.count(key.Str())) keys.insert(key.Str());
    return keys;
}

/* The saved rows of these keys staged back to default, but for the bytes a field of the preset set. */
static void StageResets(const std::set<std::string>& keys, const std::set<const Row*>& set)
{
    if (keys.empty()) return;
    for (const Row* row : SavedRows())
    {
        if (row->hd2r.empty() || !keys.count(row->hd2r[0]) || set.count(row)) continue;
        const std::vector<Row*>& same = g_catalog.Siblings(row);
        if (std::none_of(same.begin(), same.end(), [&](const Row* s) { return set.count(s) != 0; })) StageReset(row);
    }
}

StagedFields StageFields(const hfjson::Value& root, bool resets)
{
    std::map<std::string, const hfjson::Value*> byKey;
    ImportCount count;
    bool any = FieldsByKey(root, &byKey);
    NoteValueless(root, byKey, &count.left);
    std::set<std::string> reset = resets ? ResetKeys(root, byKey) : std::set<std::string>();
    /* Before the fields, since a projectile back to its own unlocks its round's rows; and again after them, since a
     * swap among the fields drops what is staged for that round. */
    StageResets(reset, {});
    std::string rest = StageAll(byKey, count);
    StageResets(reset, count.done);
    for (auto& e : byKey)
        if (!count.applied.count(e.first)) count.left.emplace(e.first, "another key of the preset sets the same value");
    for (auto& l : count.left) count.applied.erase(l.first);
    return {any ? std::to_string(count.staged) + " fields" + rest : "no fields", count.applied, count.left, count.done};
}

/* A value's name among the key's names, else its number. */
static hfjson::Value ValueName(const Row::Hd2rAs& as, double n)
{
    for (auto& [k, v] : as.names) if (v == n) return hfjson::Value::MakeString(k);
    return hfjson::Value::MakeNumber(n, n == floor(n));
}

/* A pod slot's pickup ({ref: pickup, id}, or "empty") or a name, for the value; null when it names none. */
static hfjson::Value EncodeNamed(const Row::Hd2rAs& as, double value)
{
    for (auto& [k, v] : as.names)
    {
        if (v != value) continue;
        if (as.kind == "named" || k == "empty") return hfjson::Value::MakeString(k);
        hfjson::Value pickup;
        pickup.kind = hfjson::Value::Object;
        pickup.members.emplace_back("ref", hfjson::Value::MakeString("pickup"));
        pickup.members.emplace_back("id", hfjson::Value::MakeString(k));
        return pickup;
    }
    return hfjson::Value();
}

/* A slot list: every slot's value, in order. */
static hfjson::Value EncodeSlots(const std::string& key, const Row::Hd2rAs& as, const std::map<const Row*, double>& values)
{
    hfjson::Value list;
    list.kind = hfjson::Value::Array;
    std::vector<std::pair<int, double>> slots;
    for (auto& [row, v] : values) slots.push_back({row->hd2rAs.at(key).slot, v});
    std::sort(slots.begin(), slots.end());
    bool rates = as.names.empty(); /* fire rates: all three, 0 an empty slot */
    if (!rates) while (!slots.empty() && slots.back().second == 0) slots.pop_back();
    for (auto& [slot, v] : slots) if (rates || v != 0) list.items.push_back(rates ? hfjson::Value::MakeNumber(v, false) : ValueName(as, v));
    return list;
}

/* A structured key's value as a preset stores it, from its rows' values (a slot list: every slot's, in order). */
static hfjson::Value PresetEncodeStructured(const std::string& key, const Row::Hd2rAs& as, const std::map<const Row*, double>& values)
{
    hfjson::Value list;
    if (values.empty()) return list;
    if (as.kind == "bool") return hfjson::Value::MakeBool(values.begin()->second != 0);
    if (as.kind == "reticle") return hfjson::Value::MakeBool(values.begin()->second != RETICLE_OFF);
    if (as.kind == "enum") return hfjson::Value::MakeNumber(values.begin()->second, true);
    if (as.kind == "pickup" || as.kind == "named") return EncodeNamed(as, values.begin()->second);
    if (as.kind != "slots") return list; /* "ap": the traits carry its bytes */
    return EncodeSlots(key, as, values);
}

/* A preset's {ref, id} object ({ref} alone without an id). */
static hfjson::Value RefObject(const char* ref, const std::string* id)
{
    hfjson::Value out;
    out.kind = hfjson::Value::Object;
    out.members.emplace_back("ref", hfjson::Value::MakeString(ref));
    if (id) out.members.emplace_back("id", hfjson::Value::MakeString(*id));
    return out;
}

static hfjson::Value EncodeStatus(double v)
{
    if (v == 0) return hfjson::Value::MakeString("none");
    auto s = g_catalog.statusOf.find(v);
    return s != g_catalog.statusOf.end() ? hfjson::Value::MakeString(s->second) : hfjson::Value();
}

static hfjson::Value EncodeExplosion(double v)
{
    if (v == 0) return RefObject("none", nullptr);
    auto e = g_catalog.explosionOf.find(v);
    return e != g_catalog.explosionOf.end() ? RefObject("explosion", &e->second) : hfjson::Value();
}

static hfjson::Value EncodeProjectile(double v)
{
    auto o = g_catalog.outputOf.find(v);
    return o != g_catalog.outputOf.end() ? RefObject("output", &o->second) : hfjson::Value();
}

/* A row's value as a preset stores it, or a null value when it has none HD2R Editor would read. */
static hfjson::Value PresetEncode(const Row* row, double v)
{
    const std::string& kind = row->hd2rKind;
    if (kind == "passive") { if (v < 0) return hfjson::Value::MakeString("kit"); return hfjson::Value::MakeNumber(v, true); }
    if (kind == "status") return EncodeStatus(v);
    if (kind == "explosion") return EncodeExplosion(v);
    if (kind == "projectile") return EncodeProjectile(v);
    if (row->unlimited && v == 4294967295.0) return hfjson::Value::MakeString("unlimited");
    return hfjson::Value::MakeNumber(v, row->Whole());
}

/* A structured key's rows and their values: saved, else as shown; staged: with what is staged. */
static std::map<const Row*, double> KeyValues(const std::string& key, bool staged)
{
    std::map<const Row*, double> values;
    auto range = g_catalog.byHd2r.equal_range(key);
    for (auto it = range.first; it != range.second; ++it)
    {
        double s;
        if (!staged && Saved(it->second, &s)) values[it->second] = s;
        else if (RowView view = ViewOf(it->second, staged); view.has) values[it->second] = view.value;
    }
    return values;
}

/* The rows a preset is written from: the saved ones, or those with a value staged. */
static std::vector<const Row*> PresetRows(bool staged)
{
    if (!staged) return SavedRows();
    std::vector<const Row*> rows;
    for (auto& p : g_pending) if (!p.second.reset && !p.first->hd2r.empty()) rows.push_back(p.first);
    return rows;
}

/* The changes by preset key (a key once, from its first row), and the structured keys' values from all their rows. */
static void CollectFields(std::map<std::string, std::pair<const Row*, double>>& fields, std::map<std::string, hfjson::Value>& structured, bool staged)
{
    for (const Row* row : PresetRows(staged))
    {
        double v = staged ? g_pending[row].value : 0;
        if (row->hd2r.empty() || (!staged && !Saved(row, &v))) continue;
        auto as = row->hd2rAs.find(row->hd2r[0]);
        if (as == row->hd2rAs.end()) { fields.emplace(row->hd2r[0], std::make_pair(row, v)); continue; }
        if (structured.count(row->hd2r[0])) continue;
        hfjson::Value value = PresetEncodeStructured(row->hd2r[0], as->second, KeyValues(row->hd2r[0], staged));
        if (!value.IsNull()) structured[row->hd2r[0]] = value;
        fields.emplace(row->hd2r[0], std::make_pair(row, v));
    }
}

/* The preset's fields list ({key, value, label}), of the keys whose value HD2R Editor would read; *written how many. */
static hfjson::Value FieldList(const std::map<std::string, std::pair<const Row*, double>>& fields, const std::map<std::string, hfjson::Value>& structured,
    int* written)
{
    hfjson::Value list;
    list.kind = hfjson::Value::Array;
    for (auto& f : fields)
    {
        auto s = structured.find(f.first);
        hfjson::Value value = s != structured.end() ? s->second : PresetEncode(f.second.first, f.second.second);
        if (value.IsNull()) continue;
        hfjson::Value field;
        field.kind = hfjson::Value::Object;
        field.members.emplace_back("key", hfjson::Value::MakeString(f.first));
        field.members.emplace_back("value", value);
        field.members.emplace_back("label", hfjson::Value::MakeString(f.second.first->object->name + SEP + f.second.first->label));
        list.items.push_back(field);
        (*written)++;
    }
    return list;
}

/* The saved changes that none of the preset's fields holds: they have no key in it, or no value it can write. */
static hfjson::Value LeftOut(const hfjson::Value& fields)
{
    std::set<std::string> keys, labels;
    for (const hfjson::Value& f : fields.items) keys.insert(f.GetString("key"));
    auto held = [&](const Row* row) { return !row->hd2r.empty() && keys.count(row->hd2r[0]) != 0; };
    for (const Row* row : SavedRows())
    {
        const std::vector<Row*>& same = g_catalog.Siblings(row);
        if (!held(row) && std::none_of(same.begin(), same.end(), held)) labels.insert(row->object->name + SEP + row->label);
    }
    hfjson::Value list;
    list.kind = hfjson::Value::Array;
    for (auto& label : labels) list.items.push_back(hfjson::Value::MakeString(label));
    return list;
}

std::string PresetText(const std::string& name, int* written, int flags)
{
    std::map<std::string, std::pair<const Row*, double>> fields;
    std::map<std::string, hfjson::Value> structured; /* flags, named values, slot lists: from every slot's row */
    CollectFields(fields, structured, (flags & PRESET_STAGED) != 0);
    SYSTEMTIME now;
    GetSystemTime(&now);
    char created[32];
    snprintf(created, sizeof created, "%04d-%02d-%02dT%02d:%02d:%02dZ", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
    hfjson::Value root;
    root.kind = hfjson::Value::Object;
    hfjson::Value list = FieldList(fields, structured, written);
    root.members.emplace_back("format", hfjson::Value::MakeString("hd2r-editor-preset"));
    root.members.emplace_back("version", hfjson::Value::MakeNumber(1, true));
    root.members.emplace_back("name", hfjson::Value::MakeString(name.substr(0, 40)));
    root.members.emplace_back("editor", hfjson::Value::MakeString("HellForge"));
    root.members.emplace_back("runtime", hfjson::Value::MakeString(g_catalog.hd2rRuntime));
    root.members.emplace_back("created", hfjson::Value::MakeString(created));
    if (flags & PRESET_BACKUP) root.members.emplace_back("backup", hfjson::Value::MakeBool(true));
    if (flags & PRESET_LEFT_OUT) root.members.emplace_back("left_out", LeftOut(list));
    root.members.emplace_back("fields", list);
    return hfjson::Write(root);
}

/* The saved changes written as a preset named name at path, then the list read again with it selected: how many
 * fields, or -1 (toasted) when there is nothing to write or it could not be written. */
static int WritePreset(const std::wstring& path, const std::string& name)
{
    if (SavedRows().empty()) { Toast("Nothing to save: no change is saved yet", PENDING); return -1; }
    int written = 0;
    std::string text = PresetText(name, &written);
    CreateDirectoryW(PresetWriteFolder().c_str(), nullptr);
    if (!hfjson::WriteAtomically(path, text)) { Toast("The preset could not be written", ERROR_); return -1; }
    ScanPresets();
    for (int i = 0; i < (int)g_presets.size(); i++) if (g_presets[i].path == path) g_preset = i;
    Sound(sounds::APPLY);
    return written;
}

static std::string Stamped(const char* what)
{
    SYSTEMTIME now;
    GetSystemTime(&now);
    char name[64];
    snprintf(name, sizeof name, "%s %04d-%02d-%02d %02d%02d%02d", what, now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
    return name;
}

constexpr size_t BACKUPS_KEPT = 10; /* of each kind: a sandboxed session copies out 100 presets at most, the player's own among them */

/* "<what> 2026-12-28 075727.hd2rpreset.json", as Stamped names them. */
static bool IsBackupName(const std::wstring& file, const std::wstring& what)
{
    static const std::wstring shape = L" 0000-00-00 000000.hd2rpreset.json";
    if (file.size() != what.size() + shape.size() || file.compare(0, what.size(), what) != 0) return false;
    for (size_t i = 0; i < shape.size(); i++)
    {
        wchar_t c = file[what.size() + i];
        if (shape[i] == L'0' ? c < L'0' || c > L'9' : c != shape[i]) return false;
    }
    return true;
}

/* Still as the editor wrote it: SAVE OVER makes it the player's own preset, without the mark. title: its name. */
static bool IsBackupFile(const std::wstring& path, std::string* title = nullptr)
{
    std::string text, error;
    hfjson::Value root;
    if (!hfjson::ReadFile(path, &text) || !hfjson::Parse(text, &root, &error) || !root.GetBool("backup")) return false;
    if (title != nullptr) *title = root.GetString("name");
    return true;
}

static std::vector<std::wstring> BackupNames(const std::wstring& what)
{
    std::vector<std::wstring> names;
    WIN32_FIND_DATAW found;
    HANDLE find = FindFirstFileW((PresetWriteFolder() + L"\\" + what + L" *.hd2rpreset.json").c_str(), &found);
    if (find == INVALID_HANDLE_VALUE) return names;
    do
        if (!(found.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) && IsBackupName(found.cFileName, what))
            names.push_back(found.cFileName);
    while (FindNextFileW(find, &found));
    FindClose(find);
    std::sort(names.begin(), names.end());
    return names;
}

/* The backups under one title: how many, and those that may go, oldest first. */
struct Titled { size_t count = 0; std::vector<std::wstring> old; };

/* The editor's own among these files, by title; one named by its date has none. written: the one that stays. */
static std::map<std::string, Titled> ByTitle(const std::vector<std::wstring>& names, const std::wstring& written)
{
    std::map<std::string, Titled> titles;
    for (const std::wstring& name : names)
    {
        std::string title;
        if (!IsBackupFile(PresetWriteFolder() + L"\\" + name, &title)) continue;
        if (hfjson::Wide(title) + L".hd2rpreset.json" == name) title.clear();
        titles[title].count++;
        if (name != written) titles[title].old.push_back(name);
    }
    return titles;
}

/* a loses one before b: it has more, or as many and an older one. */
static bool GoesFirst(const Titled& a, const Titled& b)
{
    if (a.old.empty() || b.old.empty()) return !a.old.empty();
    return a.count != b.count ? a.count > b.count : a.old[0] < b.old[0];
}

/* Past BACKUPS_KEPT the title with the most loses its oldest, so a mod that applies often pushes out only its own.
 * Never the one just written (the clock may have been set back). */
static void PruneBackups(const std::wstring& what, const std::wstring& written)
{
    const std::vector<std::wstring> names = BackupNames(what);
    if (names.size() <= BACKUPS_KEPT) return;
    std::map<std::string, Titled> titles = ByTitle(names, written);
    size_t kept = 0;
    for (auto& t : titles) kept += t.second.count;
    for (; kept > BACKUPS_KEPT; kept--)
    {
        Titled& most = std::min_element(titles.begin(), titles.end(), [](const auto& a, const auto& b) { return GoesFirst(a.second, b.second); })->second;
        if (most.old.empty()) return;
        DeleteFileW((PresetWriteFolder() + L"\\" + most.old[0]).c_str());
        most.old.erase(most.old.begin());
        most.count--;
    }
}

/* At most 40 bytes, cut between characters. */
static std::string Title(const std::string& text)
{
    size_t n = 40;
    if (text.size() <= n) return text;
    while (n > 0 && ((unsigned char)text[n] & 0xC0) == 0x80) n--;
    return text.substr(0, n);
}

/* The last backup of each kind this game wrote. */
struct Written { std::wstring path; std::string fields; };
static Written g_lastBackup[2];

static bool Backup(const char* what, bool staged, const std::string& title)
{
    if (PresetRows(staged).empty()) return true;
    std::string name = Stamped(what);
    int written = 0;
    std::string text = PresetText(title.empty() ? name : title, &written, PRESET_BACKUP | (staged ? PRESET_STAGED : 0));
    std::string fields = text.substr(text.find("\"fields\""));
    const Written& last = g_lastBackup[staged];
    if (fields == last.fields && !last.path.empty() && IsBackupFile(last.path)) return true; /* it holds the same */
    CreateDirectoryW(PresetWriteFolder().c_str(), nullptr);
    std::wstring file = hfjson::Wide(name) + L".hd2rpreset.json", path = PresetWriteFolder() + L"\\" + file;
    if (!hfjson::WriteAtomically(path, text)) return false;
    g_lastBackup[staged] = {path, fields};
    PruneBackups(hfjson::Wide(what), file);
    return true;
}

bool BackupPreset(const std::string& title)
{
    std::string shown = Title(title);
    if (!Backup("Backup", false, shown) || !Backup("Backup staged", true, shown)) return false;
    /* the player may be in PRESETS: the one they selected stays selected */
    std::wstring selected = g_preset >= 0 && g_preset < (int)g_presets.size() ? g_presets[g_preset].path : L"";
    ScanPresets();
    for (int i = 0; i < (int)g_presets.size(); i++) if (g_presets[i].path == selected) g_preset = i;
    return true;
}

static std::string Changes(int n) { return std::to_string(n) + " saved change" + (n == 1 ? "" : "s"); }

static void ExportPreset()
{
    std::string name = Stamped("HellForge");
    int written = WritePreset(PresetWriteFolder() + L"\\" + hfjson::Wide(name) + L".hd2rpreset.json", name);
    if (written >= 0) Toast(Changes(written) + " exported as " + name, OK);
}

/* SAVE OVER: the first click arms the row's button for a few seconds, the second writes the saved changes into that
 * preset's file under its own name (a sandboxed session writes its copy, which the list then shows, as EXPORT does). */
static struct { int row = -1; float until = 0; } g_saveOver;

static void SaveOverPreset(int i)
{
    const PresetFile& p = g_presets[i];
    if (g_saveOver.row != i || g_time > g_saveOver.until)
    {
        g_saveOver = {i, g_time + 4.0f};
        Sound(sounds::CLICK);
        return;
    }
    g_saveOver.row = -1;
    std::string name = p.name.substr(0, 40);
    int written = WritePreset(PresetWriteFolder() + L"\\" + hfjson::Wide(p.file), name);
    if (written >= 0) Toast(Changes(written) + " saved over " + name, OK);
}

static void OpenPresetFolder()
{
    std::wstring folder = PresetFolder();
    CreateDirectoryW(folder.c_str(), nullptr);
    std::wstring command = L"explorer.exe \"" + folder + L"\"";
    STARTUPINFOW si = {sizeof si};
    PROCESS_INFORMATION pi;
    if (CreateProcessW(nullptr, &command[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
    /* a session's game may not start other programs (its job holds it alone): the folder is said instead */
    else Toast("The presets are in " + Narrow(folder), PENDING);
}

void DrawPresets(float y0, float h)
{
    float W = PANEL_W;
    g_cv.Rect(0, y0, W, h, PANEL, 1);
    g_cv.Text("PRESETS", 20, y0 + 24, T(20, TEXT, ui::TITLE));
    g_cv.Text("HD2R Editor presets (.hd2rpreset.json). IMPORT stages one for APPLY; SAVE OVER replaces it with your changes.",
        20, y0 + 47, T(SZ_SMALL, FAINT, ui::BODY, ui::LEFT, W - 520));
    float bx = W - 20;
    bx -= 150; if (Button("EXPORT", {bx, y0 + 16, 150, 34}, NORMAL, ui::Id("presetexport"))) ExportPreset();
    bx -= 160; if (Button("OPEN FOLDER", {bx, y0 + 16, 150, 34}, NORMAL, ui::Id("presetfolder"))) OpenPresetFolder();
    bx -= 130; if (Button("REFRESH", {bx, y0 + 16, 120, 34}, NORMAL, ui::Id("presetscan"))) ScanPresets();
    float hy = y0 + 66;
    if (g_presetResult.shown)
    {
        g_cv.Text(g_presetResult.name + ":  " + Translated(g_presetResult.text), 20, hy + 12, Raw(T(SZ_SMALL, g_presetResult.colour, ui::BODY, ui::LEFT, W - 40)));
        hy += 26;
    }
    g_cv.Rect(0, hy, W, 22, HEADER, 2);
    g_cv.Text("PRESET", 20, hy + 11, T(SZ_TINY, FAINT, ui::TITLE));
    g_cv.Text("FILE", 420, hy + 11, T(SZ_TINY, FAINT, ui::TITLE));
    g_cv.Text("FIELDS", W - 452, hy + 11, T(SZ_TINY, FAINT, ui::TITLE, ui::RIGHT));
    g_cv.Text("MADE WITH", W - 262, hy + 11, T(SZ_TINY, FAINT, ui::TITLE, ui::RIGHT));
    if (g_presets.empty())
        g_cv.Text("No presets yet. OPEN FOLDER and put .hd2rpreset.json files there, or EXPORT your saved changes.", 20, hy + 44, T(SZ_SMALL, FAINT));
    ListOpts o;
    o.x = 0; o.y = hy + 24; o.w = W; o.h = y0 + h - hy - 28; o.rowH = 36; o.count = (int)g_presets.size(); o.selected = g_preset; o.key = "presets"; o.focused = true;
    o.click = [&](int i) { if (g_preset == i && g_presets[i].error.empty()) ImportPreset(g_presets[i]); else g_preset = i; };
    o.draw = [&](int i, float x, float y, float lw, float rh, bool hovered) {
        const PresetFile& p = g_presets[i];
        bool selected = i == g_preset;
        if (selected) { g_cv.Rect(x + 8, y + 2, lw - 16, rh - 4, SELECT, 2); g_cv.Rect(x + 8, y + 2, 3, rh - 4, GOLD, 3); }
        else if (hovered) g_cv.Rect(x + 8, y + 2, lw - 16, rh - 4, HOVER, 2);
        float cy = y + rh / 2;
        g_cv.Text(p.error.empty() ? p.name : p.file, x + 20, cy, Raw(T(SZ_LABEL, p.error.empty() ? (selected ? TEXT : DIM) : FAINT, ui::BODY, ui::LEFT, 380)));
        TextOpts second = T(SZ_SMALL, p.error.empty() ? FAINT : ERROR_, ui::BODY, ui::LEFT, lw - 420 - 610);
        second.shown = p.error.empty();
        g_cv.Text(p.error.empty() ? p.file : p.error, x + 420, cy, second);
        if (p.error.empty())
        {
            g_cv.Text(std::to_string(p.fields), x + lw - 452, cy, T(SZ_SMALL, DIM, ui::BODY, ui::RIGHT, 80));
            g_cv.Text(p.editor.empty() ? "?" : p.editor + (p.runtime.empty() ? "" : "  (" + p.runtime + ")"), x + lw - 262, cy, Raw(T(SZ_TINY, FAINT, ui::BODY, ui::RIGHT, 170)));
        }
    };
    o.after = [&](int i, float x, float y, float lw, float rh) {
        if (!g_presets[i].error.empty()) return;
        if (Button("IMPORT", {x + lw - 116, y + 4, 100, rh - 8}, PRIMARY, ui::Id("presetimport", (uint64_t)i)))
        { g_preset = i; ImportPreset(g_presets[i]); }
        bool armed = g_saveOver.row == i && g_time <= g_saveOver.until;
        if (Button(armed ? "CONFIRM?" : "SAVE OVER", {x + lw - 246, y + 4, 120, rh - 8}, armed ? DANGER : NORMAL, ui::Id("presetover", (uint64_t)i)))
        { g_preset = i; SaveOverPreset(i); }
    };
    List(o);
}
} // namespace editorapp
