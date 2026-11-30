// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
#include "npc/motion_table.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <vector>

namespace aoc::worldd::npc {

namespace {

std::vector<std::string> split_tabs(const std::string& line) {
    std::vector<std::string> out;
    size_t start = 0;
    for (;;) {
        const size_t tab = line.find('\t', start);
        if (tab == std::string::npos) {
            out.push_back(line.substr(start));
            return out;
        }
        out.push_back(line.substr(start, tab - start));
        start = tab + 1;
    }
}

std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out;
    size_t start = 0;
    for (;;) {
        const size_t at = s.find(sep, start);
        if (at == std::string::npos) {
            out.push_back(s.substr(start));
            return out;
        }
        out.push_back(s.substr(start, at - start));
        start = at + 1;
    }
}

bool number(const std::string& s, double* v) {
    if (s.empty()) return false;
    char* end = nullptr;
    *v = std::strtod(s.c_str(), &end);
    return end && *end == 0 && std::isfinite(*v);
}

}  // namespace
// built with Cyb and C | O | A

bool MotionTable::parse(const std::string& text, std::string& error) {
    std::map<std::string, MotionStats> rows;
    std::istringstream in(text);
    std::string line;
    size_t n = 0;
    bool header = false;
    bool gameplay_tags = false;   // the header names the gameplay_tags column last
    while (std::getline(in, line)) {
        ++n;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        if (!header) {
            if (line.rfind("archetype\t", 0) != 0) {
                error = "npc_motion.tsv: line " + std::to_string(n) + " is not the header";
                return false;
            }
            header = true;
            const auto names = split_tabs(line);
            gameplay_tags = !names.empty() && names.back() == "gameplay_tags";
            continue;
        }
        const auto f = split_tabs(line);
        MotionStats m;
        if ((f.size() != 13 && f.size() != 17 && f.size() != 21 && f.size() != 24 && f.size() != 25) || (f.size() == 25) != gameplay_tags || f[0].empty() || !number(f[2], &m.default_scale) || !number(f[4], &m.half_height) || !number(f[5], &m.radius) || !number(f[6], &m.max_walk_speed) ||
            !number(f[7], &m.max_run_speed) || !number(f[8], &m.max_acceleration) || !number(f[9], &m.rotation_rate_yaw) || !number(f[11], &m.fly_speed)) {
            error = "npc_motion.tsv: line " + std::to_string(n) + " is not an archetype, its Blueprint's facts and its numbers";
            return false;
        }
        m.parents = f[1];
        m.move_mode = f[10];
        m.tags = f[12];
        if (f.size() >= 17) {
            m.has_visuals_columns = true;
            m.mesh = f[13];
            m.anim = f[14];
            m.placeholder = f[15] == "1";
            m.hidden = f[16] == "1";
        }
        if (f.size() >= 21) {
            m.has_combat_columns = true;
            const auto semi = split(f[17], ';');
            if (semi.size() != 3) {
                error = "npc_motion.tsv: line " + std::to_string(n) + " has a stat list column that is not three guids";
                return false;
            }
            m.base_list = std::strtoll(semi[0].c_str(), nullptr, 10);
            m.list1 = std::strtoll(semi[1].c_str(), nullptr, 10);
            m.list2 = std::strtoll(semi[2].c_str(), nullptr, 10);
            const auto dist = split(f[18], ',');
            if (dist.size() != 8) {
                error = "npc_motion.tsv: line " + std::to_string(n) + " has a stat distribution that is not eight weights";
                return false;
            }
            for (int i = 0; i < 8; ++i) m.dist[i] = static_cast<int>(std::strtol(dist[static_cast<size_t>(i)].c_str(), nullptr, 10));
            if (!f[19].empty()) {
                for (const std::string& pair : split(f[19], ',')) {
                    const size_t colon = pair.find(':');
                    if (colon == std::string::npos) {
                        error = "npc_motion.tsv: line " + std::to_string(n) + " has an elite rank that is not level:rank";
                        return false;
                    }
                    m.elite.emplace_back(static_cast<int>(std::strtol(pair.c_str(), nullptr, 10)), static_cast<int>(std::strtol(pair.c_str() + colon + 1, nullptr, 10)));
                }
            }
            if (!f[20].empty()) {
                for (const std::string& g : split(f[20], ',')) m.rewards.push_back(std::strtoll(g.c_str(), nullptr, 10));
            }
        }
        if (f.size() == 25) m.gameplay_tags = f[24];
        if (f.size() >= 24) {   // the body's constants: empty where no Blueprint sets them
            double* const body[3] = {&m.ground_friction, &m.braking_deceleration, &m.mass};
            for (size_t i = 0; i < 3; ++i) {
                if (f[21 + i].empty()) continue;
                if (!number(f[21 + i], body[i]) || *body[i] < 0) {
                    error = "npc_motion.tsv: line " + std::to_string(n) + " has a body constant that is not a number";
                    return false;
                }
            }
        }
        if (!f[3].empty()) {
            size_t start = 0;
            for (;;) {
                const size_t comma = f[3].find(',', start);
                const std::string one = f[3].substr(start, comma == std::string::npos ? std::string::npos : comma - start);
                char* end = nullptr;
                const long long v = std::strtoll(one.c_str(), &end, 10);
                if (one.empty() || !end || *end != 0) {
                    error = "npc_motion.tsv: line " + std::to_string(n) + " has a starting alignment that is not a record guid";
                    return false;
                }
                if (v != 0) m.alignments.push_back(static_cast<int64_t>(v));   // an unset slot (the None record) names nothing
                if (comma == std::string::npos) break;
                start = comma + 1;
            }
        }
        if (m.default_scale <= 0 || m.default_scale > 50 || m.fly_speed < 0) {
            error = "npc_motion.tsv: line " + std::to_string(n) + " has a number out of range";
            return false;
        }
        if (m.half_height <= 0 || m.half_height > 2000 || m.radius <= 0 || m.max_walk_speed < 0 || m.max_run_speed < 0 || m.max_acceleration <= 0 || m.rotation_rate_yaw <= 0) {
            error = "npc_motion.tsv: line " + std::to_string(n) + " has a number out of range";
            return false;
        }
        rows[f[0]] = m;
    }
    if (!header) {
        error = "npc_motion.tsv is empty";
        return false;
    }
    rows_ = std::move(rows);
    has_gameplay_tags_ = gameplay_tags;
    return true;
}

bool MotionTable::load(const std::string& path, std::string& error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "cannot open " + path;
        return false;
    }
    std::ostringstream buf;
    buf << in.rdbuf();
    return parse(buf.str(), error);
}

std::optional<MotionStats> MotionTable::find(const std::string& archetype_path) const {
    const auto it = rows_.find(archetype_path);
    if (it == rows_.end()) return std::nullopt;
    return it->second;
}

MotionStats MotionTable::get(const std::string& archetype_path) const {
    if (const auto m = find(archetype_path)) return *m;
    return MotionStats{};
}

bool MotionTable::parse_levels(const std::string& text, std::string& error) {
    std::map<std::string, int> levels;
    size_t named = 0;
    std::istringstream in(text);
    std::string line;
    size_t n = 0;
    bool header = false;
    while (std::getline(in, line)) {
        ++n;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        const auto f = split_tabs(line);
        if (!header) {
            if (f.size() != 3 || f[0] != "blueprint" || f[1] != "level") {
                error = "npc_levels.tsv: the first line is not the header (blueprint, level, source)";
                return false;
            }
            header = true;
            continue;
        }
        char* end = nullptr;
        const long v = f.size() == 3 ? std::strtol(f[1].c_str(), &end, 10) : 0;
        if (f.size() != 3 || f[0].empty() || f[1].empty() || !end || *end != 0 || v < 0 || v > 65535) {
            error = "npc_levels.tsv: line " + std::to_string(n) + " is not a Blueprint, its level (0 to 65535) and where it was read";
            return false;
        }
        if (!levels.emplace(f[0], static_cast<int>(v)).second) {
            error = "npc_levels.tsv: line " + std::to_string(n) + " lists a Blueprint twice";
            return false;
        }
        if (v > 0) ++named;
    }
    if (!header) {
        error = "npc_levels.tsv is empty";
        return false;
    }
    levels_ = std::move(levels);
    levels_named_ = named;
    has_levels_ = true;
    return true;
}

bool MotionTable::load_levels(const std::string& path, std::string& error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "cannot open " + path;
        return false;
    }
    std::ostringstream buf;
    buf << in.rdbuf();
    return parse_levels(buf.str(), error);
}

int MotionTable::blueprint_level(const std::string& archetype_path) const {
    const auto it = levels_.find(archetype_path);
    return it == levels_.end() ? 0 : it->second;
}

// ---- the senses table ---------------------------------------------------------------------------------------------------------------------

namespace {

std::string read_all(const std::string& path, bool& ok) {
    std::ifstream in(path, std::ios::binary);
    ok = static_cast<bool>(in);
    std::ostringstream buf;
    if (ok) buf << in.rdbuf();
    return buf.str();
}

/// A number cell of the senses file: an empty cell is "not set" (-1).
bool senses_number(const std::string& cell, double* v) {
    if (cell.empty()) {
        *v = -1;
        return true;
    }
    return number(cell, v);
}

}  // namespace

bool SensesTable::parse(const std::string& senses_text, const std::string& curves_text, std::string& error) {
    std::map<std::string, SensesRow> rows;
    {
        std::istringstream in(senses_text);
        std::string line;
        bool header = false;
        size_t at = 0;
        while (std::getline(in, line)) {
            ++at;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            const std::vector<std::string> c = split_tabs(line);
            if (!header) {
                header = true;
                if (c.size() < 16 || c[0] != "archetype") {
                    error = "npc_senses.tsv: the header is not the expected one";
                    return false;
                }
                continue;
            }
            if (c.size() < 16) {
                error = "npc_senses.tsv line " + std::to_string(at) + ": " + std::to_string(c.size()) + " columns, expected 16";
                return false;
            }
            SensesRow r;
            double sight = -1, hearing = -1, detect = -1;
            const bool ok = senses_number(c[1], &r.aggro_radius) && senses_number(c[3], &r.link_radius) && senses_number(c[4], &sight) && senses_number(c[5], &r.sight_radius) &&
                            senses_number(c[6], &r.sight_vertical) && senses_number(c[7], &r.sight_cone) && senses_number(c[8], &hearing) && senses_number(c[9], &r.hearing_radius) &&
                            senses_number(c[10], &r.hearing_vertical) && senses_number(c[11], &r.threat_cooldown) && senses_number(c[12], &r.pc_interval) &&
                            senses_number(c[13], &r.leash_distance) && senses_number(c[14], &detect);
            if (!ok || c[0].empty()) {
                error = "npc_senses.tsv line " + std::to_string(at) + ": a number does not read";
                return false;
            }
            r.aggro_curve = c[2];
            r.sight = static_cast<int>(sight);
            r.hearing = static_cast<int>(hearing);
            r.detect_players = static_cast<int>(detect);
            r.leash_at_fight_start = c[15] == "combat_start";
            rows[c[0]] = std::move(r);
        }
        if (!header) {
            error = "npc_senses.tsv is empty";
            return false;
        }
    }
    std::map<std::string, std::vector<double>> curves;
    {
        std::istringstream in(curves_text);
        std::string line;
        bool header = false;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            if (!header) {
                header = true;
                continue;
            }
            const std::vector<std::string> c = split_tabs(line);
            double level = 0, factor = 0;
            if (c.size() < 3 || !number(c[1], &level) || !number(c[2], &factor) || level < 1 || level > 1000) continue;   // (a line that does not read leaves its level at the nearest one before)
            std::vector<double>& v = curves[c[0]];
            if (v.size() < static_cast<size_t>(level)) v.resize(static_cast<size_t>(level), factor);
            v[static_cast<size_t>(level) - 1] = factor;
        }
    }
    rows_ = std::move(rows);
    curves_ = std::move(curves);
    return true;
}

bool SensesTable::load(const std::string& senses_path, const std::string& curves_path, std::string& error) {
    bool ok = false;
    const std::string senses = read_all(senses_path, ok);
    if (!ok) {
        error = "cannot open " + senses_path;
        return false;
    }
    bool curves_ok = false;
    const std::string curves = read_all(curves_path, curves_ok);   // (a missing curves file leaves every factor at 1)
    return parse(senses, curves_ok ? curves : std::string(), error);
}

const SensesRow* SensesTable::find(const std::string& archetype_path) const {
    const auto it = rows_.find(archetype_path);
    return it == rows_.end() ? nullptr : &it->second;
}

double SensesTable::curve_factor(const std::string& curve, int level) const {
    if (curve.empty()) return 1.0;
    const auto it = curves_.find(curve);
    if (it == curves_.end() || it->second.empty()) return 1.0;
    const int at = std::clamp(level, 1, static_cast<int>(it->second.size()));
    return it->second[static_cast<size_t>(at) - 1];
}

}  // namespace aoc::worldd::npc
