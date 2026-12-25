#pragma once

#include <json-c/json.h>

static inline json_object *item(json_object *array, size_t i) {
    return json_object_is_type(array, json_type_array) ? json_object_array_get_idx(array, i) : NULL;
}

static inline const char *string(json_object *obj) {
    return json_object_is_type(obj, json_type_string) ? json_object_get_string(obj) : NULL;
}
