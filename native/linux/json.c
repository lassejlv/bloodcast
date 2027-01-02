#include "launcher.h"

// What the bridge sends. A missing field, or one of another kind, reads as an empty value, so lookups can be chained.

JsonNode *member(JsonObject *object, const char *name) {
    return object ? json_object_get_member(object, name) : NULL;
}

JsonObject *object_member(JsonObject *object, const char *name) {
    JsonNode *node = member(object, name);
    return node && JSON_NODE_HOLDS_OBJECT(node) ? json_node_get_object(node) : NULL;
}

JsonArray *array_member(JsonObject *object, const char *name) {
    JsonNode *node = member(object, name);
    return node && JSON_NODE_HOLDS_ARRAY(node) ? json_node_get_array(node) : NULL;
}

const char *node_text(JsonNode *node) {
    return node && JSON_NODE_HOLDS_VALUE(node) && json_node_get_value_type(node) == G_TYPE_STRING ? json_node_get_string(node) : "";
}

const char *text_member(JsonObject *object, const char *name) { return node_text(member(object, name)); }

double number_member(JsonObject *object, const char *name) {
    JsonNode *node = member(object, name);
    return node && JSON_NODE_HOLDS_VALUE(node) ? json_node_get_double(node) : 0;
}

gboolean flag_member(JsonObject *object, const char *name) {
    JsonNode *node = member(object, name);
    return node && JSON_NODE_HOLDS_VALUE(node) && json_node_get_boolean(node);
}

unsigned int array_size(JsonArray *array) { return array ? json_array_get_length(array) : 0; }

JsonObject *object_at(JsonArray *array, unsigned int index) {
    JsonNode *node = index < array_size(array) ? json_array_get_element(array, index) : NULL;
    return node && JSON_NODE_HOLDS_OBJECT(node) ? json_node_get_object(node) : NULL;
}
