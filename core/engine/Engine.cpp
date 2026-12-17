#include "core/engine/Engine.h"

#include <cmath>
#include <cstdio>
#include <sstream>

namespace cw {

FiniteInput::FiniteInput(const AudioBuffer& in) : in_(in) {
    for (int c = 0; c < in.channels() && !copy_; ++c)
        for (double v : in.channel(c))
            if (!std::isfinite(v)) {
                copy_.emplace(in);
                break;
            }
    if (!copy_) return;
    for (int c = 0; c < copy_->channels(); ++c)
        for (double& v : copy_->channel(c))
            if (!std::isfinite(v)) {
                v = 0.0;
                ++replaced_;
            }
}

ParameterSet::ParameterSet(std::vector<ParameterSpec> specs) : specs_(std::move(specs)) { resetToNeutral(); }

void ParameterSet::resetToNeutral() {
    values_.clear();
    for (const auto& s : specs_) values_[s.id] = s.neutral;
}

std::expected<void, std::string> ParameterSet::set(const std::string& id, double v) {
    for (const auto& s : specs_) {
        if (s.id != id) continue;
        if (!std::isfinite(v)) return std::unexpected("parameter '" + id + "' must be a finite number");
        if (v < s.min || v > s.max) {
            char buf[256];
            std::snprintf(buf, sizeof buf, "parameter '%s' = %g is outside its valid range [%g, %g] %s", id.c_str(), v,
                          s.min, s.max, std::string(unitSymbol(s.unit)).c_str());
            return std::unexpected(std::string(buf));
        }
        values_[id] = v;
        return {};
    }
    return std::unexpected("unknown parameter '" + id + "'");
}

std::expected<double, std::string> ParameterSet::get(const std::string& id) const {
    auto it = values_.find(id);
    if (it == values_.end()) return std::unexpected("unknown parameter '" + id + "'");
    return it->second;
}

double ParameterSet::at(const std::string& id) const { return values_.at(id); }

std::string ParameterSet::serialize() const {
    std::ostringstream os;
    os.precision(17);
    for (const auto& s : specs_) os << s.id << '=' << values_.at(s.id) << '\n';
    return os.str();
}

std::expected<void, std::string> ParameterSet::deserialize(const std::string& text) {
    std::istringstream is(text);
    std::string line;
    auto backup = values_;
    while (std::getline(is, line)) {
        if (line.empty() || line[0] == '#') continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) { values_ = backup; return std::unexpected("malformed state line: " + line); }
        const std::string key = line.substr(0, eq);
        if (key == "bypassed") continue; // handled by the engine
        double v = 0.0;
        try { v = std::stod(line.substr(eq + 1)); } catch (...) { values_ = backup; return std::unexpected("bad number in: " + line); }
        if (auto r = set(key, v); !r) { values_ = backup; return r; }
    }
    return {};
}

} // namespace cw
