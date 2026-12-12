#include <degitx/json/patch.hpp>

namespace degitx::json {

void merge_patch(Value& target, const Value& patch) {
    const Object* changes = patch.get_object();
    if (changes == nullptr) {
        target = patch;
        return;
    }
    if (!target.is_object()) {
        target = Value(Object(target.get_allocator()), target.get_allocator());
    }
    Object& object = target.as_object();
    for (const Member& member : *changes) {
        if (member.value().is_null()) {
            object.erase(member.key());
        } else {
            merge_patch(object[member.key()], member.value());
        }
    }
}

} // namespace degitx::json
