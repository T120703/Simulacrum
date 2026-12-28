#include "registry.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <iterator>
#include <limits>

namespace simulacrum::persona::detail {
namespace {
using Json = nlohmann::json;

void require(bool ok, const std::string& message) {
    if (!ok) throw std::invalid_argument(message);
}

void fields(const Json& obj, std::initializer_list<std::string> allowed) {
    require(obj.is_object(), "expected object");
    for (auto it = obj.begin(); it != obj.end(); ++it)
        require(std::find(allowed.begin(), allowed.end(), it.key()) != allowed.end(),
                "unknown field " + it.key());
}

std::string text(const Json& value) {
    require(value.is_string() && !value.get_ref<const std::string&>().empty(), "expected nonempty string");
    return value.get<std::string>();
}

double number(const Json& value) {
    require(value.is_number(), "expected number");
    return value.get<double>();
}

void apply(Definition& d, const Json& node, const Definition& defaults) {
    auto group = [&](const char* key, std::initializer_list<std::string> keys) {
        auto obj = node.value(key, Json::object());
        fields(obj, keys);
        for (auto it = obj.begin(); it != obj.end(); ++it)
            d.sources[std::string(key) + "." + it.key()] = d.id;
        return obj;
    };
    auto numeric = [&](const Json& obj, const char* key, double Definition::*member,
                       double low, double high = std::numeric_limits<double>::max()) {
        if (!obj.contains(key)) return;
        const auto& op = obj.at(key);
        double& x = d.*member;
        if (op.is_object()) {
            fields(op, {"add","multiply","reset"});
            require(op.size() == 1, key);
            if (op.contains("multiply")) x *= number(op.at("multiply"));
            else if (op.contains("add")) x += number(op.at("add"));
            else {
                require(op.at("reset") == true, key);
                x = defaults.*member;
            }
        } else x = number(op);
        require(x >= low && x <= high, std::string("out of range: ") + key);
    };
    const auto dyn = group("dynamics", {"sensitivity","decay_seconds"});
    numeric(dyn,"sensitivity",&Definition::sensitivity,0);
    numeric(dyn,"decay_seconds",&Definition::decay,0);
    require(d.decay > 0, "decay_seconds must be positive");
    const auto v = group("vigilance", {"modulation","contribution"});
    numeric(v,"modulation",&Definition::modulation,-1,1);
    numeric(v,"contribution",&Definition::contribution,-1,1);
    const auto h = group("habituation", {"enabled","rate","minimum","window_seconds"});
    d.habituation = h.value("enabled", d.habituation);
    numeric(h,"rate",&Definition::rate,0);
    numeric(h,"minimum",&Definition::minimum,0,1);
    numeric(h,"window_seconds",&Definition::window,0);

    if (node.contains("pad")) {
        const auto pad = group("pad", {"direction","offset"});
        require(pad.size() == 1, "choose direction or offset");
        const bool offset = pad.contains("offset");
        const double parent = d.direction[0];
        require(!offset || parent != 0, "offset needs parent direction");
        const auto& xyz = pad.at(offset ? "offset" : "direction");
        require(xyz.is_array() && xyz.size() == 3, "expected PAD triple");
        auto& p = d.direction;
        for (int i=0; i<3; ++i) p[i] = (offset ? p[i] : 0) + number(xyz[i]);
        const double length = std::hypot(p[0],p[1],p[2]);
        require(length > 0 && std::isfinite(length), "invalid PAD length");
        for (double& x : p) x /= length;
        require(p[0] != 0 && (!offset || (p[0]>0)==(parent>0)), "invalid hemisphere");
        d.sources["pad.direction"] = d.id;
    }
    if (node.contains("intensity_labels")) {
        const auto& labels = node.at("intensity_labels");
        require(labels.is_array(), "expected intensity_labels array");
        d.labels.clear();
        double previous = -1;
        for (const auto& item : labels) {
            fields(item, {"min","label"});
            const double min = number(item.at("min"));
            require(min >= 0 && min <= 1 && min > previous, "invalid label threshold");
            d.labels.emplace_back(min, text(item.at("label")));
            previous = min;
        }
        d.sources["intensity_labels"] = d.id;
    }
    const auto expression = group("expression", {"tags"});
    if (expression.contains("tags")) {
        const auto& tags = expression.at("tags");
        auto edit = [&](const Json& list, bool remove) {
            require(list.is_array(), "expected tag array");
            for (const auto& item : list) {
                auto tag = text(item);
                auto it = std::find(d.tags.begin(),d.tags.end(),tag);
                if (remove && it != d.tags.end()) d.tags.erase(it);
                if (!remove && it == d.tags.end()) d.tags.push_back(tag);
            }
        };
        if (tags.is_array()) {
            d.tags.clear();
            edit(tags,false);
        } else {
            fields(tags, {"append","remove"});
            if (tags.contains("remove")) edit(tags.at("remove"),true);
            if (tags.contains("append")) edit(tags.at("append"),false);
        }
    }
}

Registry resolve(const Json& root) {
    fields(root, {"schema_version","defaults","emotions"});
    require(root.at("schema_version") == 1, "unsupported schema_version");
    Definition defaults;
    defaults.id = "defaults";
    const auto base = root.value("defaults", Json::object());
    fields(base, {"dynamics","habituation","vigilance","expression"});
    apply(defaults,base,Definition{});
    const auto& rows = root.at("emotions");
    require(rows.is_array(), "expected emotions array");
    std::unordered_map<std::string,std::size_t> ids;
    for (std::size_t i=0; i<rows.size(); ++i) {
        const auto& row = rows[i];
        fields(row, {"id","label","family","description","extends","abstract","pad",
                     "dynamics","vigilance","habituation","expression","intensity_labels"});
        const auto id = text(row.at("id"));
        require(ids.emplace(id,i).second, "duplicate id " + id);
    }

    // Follow parent chains iteratively so file order and depth are independent.
    std::vector<Definition> resolved(rows.size());
    enum Mark { fresh, visiting, done };
    std::vector<Mark> marks(rows.size(),fresh);
    Registry registry{};
    for (std::size_t i=0; i<rows.size(); ++i) {
        std::vector<std::size_t> chain;
        auto j = i;
        const Definition* parent = &defaults;
        while (marks[j] != done) {
            require(marks[j] != visiting, "cycle at " + text(rows[j].at("id")));
            marks[j] = visiting;
            chain.push_back(j);
            if (!rows[j].contains("extends")) break;
            const auto id = text(rows[j].at("extends"));
            require(ids.count(id), "missing parent " + id);
            j = ids.at(id);
        }
        if (marks[j] == done) parent = &resolved[j];
        while (!chain.empty()) {
            j = chain.back();
            chain.pop_back();
            auto& d = resolved[j];
            const auto& row = rows[j];
            d = *parent;
            d.id = text(row.at("id"));
            d.label = row.value("label",d.id);
            d.description = row.value("description",std::string{});
            d.family = row.value("family",parent->family.empty() ? d.id : parent->family);
            require(!d.family.empty(), "empty family for " + d.id);
            try {
                apply(d,row,defaults);
                require(row.value("abstract",false) || d.direction[0]!=0, "missing PAD direction");
            } catch (const std::exception& e) {
                throw std::invalid_argument(d.id + ": " + e.what());
            }
            marks[j] = done;
            parent = &d;
        }
        if (!rows[i].value("abstract",false)) {
            registry.index.emplace(resolved[i].id,registry.entries.size());
            registry.entries.push_back(resolved[i]);
        }
    }
    require(!registry.entries.empty(), "no concrete emotions");
    return registry;
}
} // namespace

std::shared_ptr<const Registry> load(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error("cannot read " + path.string());
    try {
        const auto root = Json::parse(input);
        const auto key = root.dump();
        static std::mutex mutex;
        static std::unordered_map<std::string,std::weak_ptr<const Registry>> cache;
        std::lock_guard<std::mutex> guard(mutex);
        for (auto it=cache.begin(); it!=cache.end(); )
            it = it->second.expired() ? cache.erase(it) : std::next(it);
        if (auto it = cache.find(key); it != cache.end())
            if (auto existing = it->second.lock()) return existing;
        auto registry = std::make_shared<Registry>(resolve(root));
        // Stable content revision, independent of whitespace and object key order.
        registry->revision = 14695981039346656037ULL;
        for (unsigned char c : key)
            registry->revision = (registry->revision ^ c) * 1099511628211ULL;
        cache.emplace(key,registry);
        return registry;
    } catch (const std::exception& e) {
        throw std::invalid_argument(path.string() + ": " + e.what());
    }
}
} // namespace simulacrum::persona::detail
