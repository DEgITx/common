#include <degitx/core/ascii.hpp>
#include <degitx/core/assert.hpp>
#include <degitx/core/detail/immortal.hpp>
#include <degitx/core/strings.hpp>
#include <degitx/log/category.hpp>

#include <algorithm>
#include <array>
#include <format>
#include <mutex>
#include <string>
#include <utility>

namespace degitx::log {

std::string_view to_string(Level level) noexcept {
    switch (level) {
    case Level::trace:
        return "trace";
    case Level::debug:
        return "debug";
    case Level::info:
        return "info";
    case Level::warn:
        return "warn";
    case Level::error:
        return "error";
    case Level::off:
        return "off";
    }
    return "unknown";
}

Result<Level> parse_level(std::string_view text) {
    static constexpr std::array kLevels = {Level::trace, Level::debug, Level::info,
                                           Level::warn,  Level::error, Level::off};
    for (const Level level : kLevels) {
        if (iequals(text, to_string(level))) {
            return level;
        }
    }
    if (iequals(text, "warning")) {
        return Level::warn;
    }
    return Error{Errc::invalid_argument, std::format("unknown log level '{}'", text)};
}

void Category::invalid_category_name() noexcept {
    DEGITX_CHECK_MSG(false, "log category names are ASCII letters, digits and '_-.'");
}

namespace detail {

// The registered categories and the level specification. Process-wide and never destroyed, so
// categories may register and unregister during static initialization and destruction.
class CategoryRegistry {
public:
    struct Override {
        std::string name;
        Level level = kDefaultLevel;
    };

    static CategoryRegistry& instance() noexcept {
        static degitx::detail::Immortal<CategoryRegistry> registry;
        return *registry;
    }

    void add(CategoryRegistration& registration) noexcept {
        const std::lock_guard lock(mutex_);
        registration.next_ = head_;
        head_ = &registration;
        registration.category_->set_level(level_for(registration.category_->name()));
    }

    void remove(CategoryRegistration& registration) noexcept {
        const std::lock_guard lock(mutex_);
        for (CategoryRegistration** link = &head_; *link != nullptr; link = &(*link)->next_) {
            if (*link == &registration) {
                *link = registration.next_;
                return;
            }
        }
    }

    void configure(Level default_level, std::vector<Override> overrides) {
        const std::lock_guard lock(mutex_);
        default_level_ = default_level;
        overrides_ = std::move(overrides);
        for (const CategoryRegistration* entry = head_; entry != nullptr; entry = entry->next_) {
            entry->category_->set_level(level_for(entry->category_->name()));
        }
    }

    [[nodiscard]] std::vector<CategoryInfo> list() {
        std::vector<CategoryInfo> result;
        {
            const std::lock_guard lock(mutex_);
            for (const CategoryRegistration* entry = head_; entry != nullptr;
                 entry = entry->next_) {
                result.push_back(
                    {.name = entry->category_->name(), .level = entry->category_->level()});
            }
        }
        std::ranges::sort(result, {}, &CategoryInfo::name);
        return result;
    }

private:
    friend class degitx::detail::Immortal<CategoryRegistry>;
    CategoryRegistry() = default;

    // The longest override that is the name itself or one of its dotted ancestors.
    [[nodiscard]] Level level_for(std::string_view name) const noexcept {
        Level level = default_level_;
        std::size_t best = 0;
        for (const Override& entry : overrides_) {
            const bool matches =
                name.starts_with(entry.name) &&
                (name.size() == entry.name.size() || name[entry.name.size()] == '.');
            if (matches && entry.name.size() >= best) {
                best = entry.name.size();
                level = entry.level;
            }
        }
        return level;
    }

    std::mutex mutex_;
    CategoryRegistration* head_ = nullptr;
    Level default_level_ = kDefaultLevel;
    std::vector<Override> overrides_;
};

CategoryRegistration::CategoryRegistration(const Category& category) noexcept
    : category_(&category) {
    CategoryRegistry::instance().add(*this);
}

CategoryRegistration::~CategoryRegistration() {
    CategoryRegistry::instance().remove(*this);
}

} // namespace detail

Status set_levels(std::string_view specification) {
    Level default_level = kDefaultLevel;
    std::vector<detail::CategoryRegistry::Override> overrides;
    for (const std::string_view raw : split(specification, ',')) {
        const std::string_view item = trim(raw);
        if (item.empty()) {
            continue;
        }
        const auto parts = split_once(item, '=');
        if (!parts) {
            DEGITX_TRY_ASSIGN(default_level, parse_level(item).with_context("log levels"));
            continue;
        }
        const std::string_view name = trim(parts->first);
        if (!Category::is_valid_name(name)) {
            return Error{Errc::invalid_argument,
                         std::format("log levels: invalid category name in '{}'", item)};
        }
        DEGITX_TRY_ASSIGN(const Level level,
                          parse_level(trim(parts->second)).with_context("log levels"));
        // Later items win: replace an earlier override of the same name.
        const auto same =
            std::ranges::find(overrides, name, &detail::CategoryRegistry::Override::name);
        if (same != overrides.end()) {
            same->level = level;
        } else {
            overrides.push_back({.name = std::string(name), .level = level});
        }
    }
    detail::CategoryRegistry::instance().configure(default_level, std::move(overrides));
    return {};
}

std::vector<CategoryInfo> categories() {
    return detail::CategoryRegistry::instance().list();
}

} // namespace degitx::log
