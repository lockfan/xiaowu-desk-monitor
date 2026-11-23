#pragma once

#include "agenda_json_stream.hpp"

#include <stddef.h>
#include <string.h>

namespace agenda_dida_stream {

struct Span {
    size_t begin = 0;
    size_t end = 0;
    bool present = false;
};

// Object-member iteration is exposed through this callback so callers can walk
// already validated JSON without building a DOM or allocating a member list.
using MemberCallback = bool (*)(void *, const char *, size_t, const Span &,
                                agenda_json_stream::ValueKind);

struct IterateMembers {
    const char *input = nullptr;
    size_t base = 0;
    MemberCallback callback = nullptr;
    void *context = nullptr;
};

inline bool iterate_member_callback(void *context, const agenda_json_stream::ValueSpan &value) {
    auto *iterator = static_cast<IterateMembers *>(context);
    if (value.depth != 1) return true;
    const Span span{iterator->base + value.begin, iterator->base + value.end, true};
    return iterator->callback(iterator->context, iterator->input + iterator->base + value.key_begin,
                              value.key_length, span, value.kind);
}

inline bool for_each_member(const char *input, const Span &object, MemberCallback callback, void *context) {
    if (!input || !object.present || object.end <= object.begin || input[object.begin] != '{' || !callback)
        return false;
    IterateMembers iterator{input, object.begin, callback, context};
    agenda_json_stream::Scanner scanner(input + object.begin, object.end - object.begin,
        nullptr, nullptr, iterate_member_callback, &iterator);
    return scanner.scan();
}

struct FindMember {
    const char *wanted = nullptr;
    size_t wanted_length = 0;
    Span value{};
    bool found = false;
};

inline bool find_member_callback(void *context, const char *key, size_t key_length, const Span &value,
                                 agenda_json_stream::ValueKind) {
    auto *find = static_cast<FindMember *>(context);
    if (!find->found && key_length == find->wanted_length &&
        memcmp(key, find->wanted, key_length) == 0) {
        find->value = value;
        find->found = true;
    }
    return true;
}

inline bool find_member(const char *input, const Span &object, const char *key, Span &value) {
    if (!key) return false;
    FindMember find{key, strlen(key)};
    if (!for_each_member(input, object, find_member_callback, &find)) return false;
    value = find.value;
    return find.found;
}

inline bool object_has_member(const char *input, const Span &object, const char *key) {
    Span ignored{};
    return find_member(input, object, key, ignored);
}

struct FirstArrayObject {
    Span first{};
    bool seen = false;
    bool is_object = false;
};

inline bool first_array_value(void *context, const agenda_json_stream::ValueSpan &value) {
    auto *first = static_cast<FirstArrayObject *>(context);
    if (value.depth != 1 || first->seen) return true;
    first->seen = true;
    first->is_object = value.kind == agenda_json_stream::ValueKind::object;
    first->first = {value.begin, value.end, true};
    return true;
}

inline bool task_array_candidate(const char *input, const Span &array) {
    if (!input || !array.present || array.end <= array.begin || input[array.begin] != '[') return false;
    FirstArrayObject first{};
    agenda_json_stream::Scanner scanner(input + array.begin, array.end - array.begin,
        nullptr, nullptr, first_array_value, &first);
    if (!scanner.scan() || !first.seen || !first.is_object) return false;
    Span task{array.begin + first.first.begin, array.begin + first.first.end, true};
    const bool has_task_id = object_has_member(input, task, "taskId") ||
        object_has_member(input, task, "task_id");
    const bool has_task_field = object_has_member(input, task, "title") ||
        object_has_member(input, task, "content") || object_has_member(input, task, "dueDate") ||
        object_has_member(input, task, "due_date") || object_has_member(input, task, "completedTime") ||
        object_has_member(input, task, "completed_time");
    return has_task_id || (object_has_member(input, task, "id") && has_task_field);
}

struct NamedLookup {
    const char *input = nullptr;
    const char *wanted = nullptr;
    Span nested{};
    bool found = false;
};

inline bool named_child(void *context, const char *key, size_t key_length, const Span &value,
                        agenda_json_stream::ValueKind kind) {
    auto *lookup = static_cast<NamedLookup *>(context);
    const size_t wanted_length = strlen(lookup->wanted);
    if (lookup->found || key_length != wanted_length || memcmp(key, lookup->wanted, wanted_length) != 0)
        return true;
    if (kind == agenda_json_stream::ValueKind::array || kind == agenda_json_stream::ValueKind::object) {
        lookup->nested = value;
        lookup->found = true;
    }
    return true;
}

struct AnyChildSearch {
    const char *input = nullptr;
    Span records{};
    bool found = false;
    bool failed = false;
    unsigned depth = 0;
};

inline bool search_any_child(void *context, const char *, size_t, const Span &value,
                             agenda_json_stream::ValueKind kind);

inline bool find_records(const char *input, const Span &value, Span &records, unsigned depth = 0) {
    if (!input || !value.present || value.end <= value.begin || depth > 5) return false;
    if (input[value.begin] == '[') {
        records = value;
        return true;
    }
    if (input[value.begin] != '{') return false;

    static constexpr const char *priority_keys[] = {
        "tasks", "todos", "items", "results", "data", "taskList", "task_list", "records", "result"
    };
    for (const char *key : priority_keys) {
        NamedLookup lookup{input, key};
        if (!for_each_member(input, value, named_child, &lookup) || !lookup.found) continue;
        if (input[lookup.nested.begin] == '[') {
            records = lookup.nested;
            return true;
        }
        if (find_records(input, lookup.nested, records, depth + 1)) return true;
    }

    AnyChildSearch search{input, {}, false, false, depth};
    if (!for_each_member(input, value, search_any_child, &search) || search.failed) return false;
    if (!search.found) return false;
    records = search.records;
    return true;
}

inline bool search_any_child(void *context, const char *, size_t, const Span &value,
                             agenda_json_stream::ValueKind kind) {
    auto *search = static_cast<AnyChildSearch *>(context);
    if (search->found || (kind != agenda_json_stream::ValueKind::array && kind != agenda_json_stream::ValueKind::object))
        return true;
    if (kind == agenda_json_stream::ValueKind::array) {
        if (task_array_candidate(search->input, value)) {
            search->records = value;
            search->found = true;
        }
        return true;
    }
    if (find_records(search->input, value, search->records, search->depth + 1)) search->found = true;
    return true;
}

struct Envelope {
    Span result{};
    bool valid_json = false;
    bool has_result = false;
    bool has_error = false;
    bool duplicate_control_member = false;
};

struct EnvelopeCapture {
    const char *input = nullptr;
    size_t length = 0;
    Envelope envelope{};
    bool saw_result = false;
    bool saw_error = false;
};

inline bool envelope_value(void *context, const agenda_json_stream::ValueSpan &value) {
    auto *capture = static_cast<EnvelopeCapture *>(context);
    if (value.depth != 1) return true;
    const char *key = capture->input + value.key_begin;
    if (value.key_length == 6 && memcmp(key, "result", 6) == 0) {
        if (capture->saw_result) capture->envelope.duplicate_control_member = true;
        capture->saw_result = true;
        capture->envelope.result = {value.begin, value.end, true};
        capture->envelope.has_result = true;
    } else if (value.key_length == 5 && memcmp(key, "error", 5) == 0) {
        if (capture->saw_error) capture->envelope.duplicate_control_member = true;
        capture->saw_error = true;
        capture->envelope.has_error = true;
    }
    return true;
}

inline bool scan_envelope(const char *input, size_t length, Envelope &envelope) {
    if (!input || !length || input[0] != '{') return false;
    EnvelopeCapture capture{input, length, {}};
    agenda_json_stream::Scanner scanner(input, length, nullptr, nullptr, envelope_value, &capture);
    if (!scanner.scan()) return false;
    if (capture.envelope.duplicate_control_member) return false;
    capture.envelope.valid_json = true;
    envelope = capture.envelope;
    return true;
}

struct TaskCallback {
    using Function = bool (*)(void *, const Span &);
    Function function = nullptr;
    void *context = nullptr;
    size_t count = 0;
    size_t base = 0;
    bool invalid_element = false;
};

inline bool task_value(void *context, const agenda_json_stream::ValueSpan &value) {
    auto *callback = static_cast<TaskCallback *>(context);
    if (value.depth != 1) return true;
    if (value.kind != agenda_json_stream::ValueKind::object) {
        callback->invalid_element = true;
        return false;
    }
    if (!callback->function(callback->context,
        {callback->base + value.begin, callback->base + value.end, true})) return false;
    ++callback->count;
    return true;
}

inline bool for_each_task(const char *input, const Span &array, TaskCallback::Function function,
                          void *context, size_t &count) {
    count = 0;
    if (!input || !array.present || array.end <= array.begin || input[array.begin] != '[' || !function)
        return false;
    TaskCallback callback{function, context, 0, array.begin};
    agenda_json_stream::Scanner scanner(input + array.begin, array.end - array.begin,
        nullptr, nullptr, task_value, &callback);
    if (!scanner.scan() || callback.invalid_element) return false;
    count = callback.count;
    return true;
}

} // namespace agenda_dida_stream
