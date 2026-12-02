#ifndef HA_JSON_H
#define HA_JSON_H

/*
 * Small JSON reader for the bridge's answers: parses into a tree, read-only
 * lookups, one free. Depth is limited to 64 levels.
 */
typedef enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ } jtype;

typedef struct jval {
    jtype t;
    double n;              /* J_NUM, J_BOOL (0/1) */
    char *s;               /* J_STR, UTF-8 */
    struct jval *items;    /* J_ARR / J_OBJ children */
    char **keys;           /* J_OBJ keys, parallel to items */
    int count;
} jval;

jval *json_parse(const char *text);   /* NULL on malformed input */
void json_free(jval *v);

const jval *json_get(const jval *obj, const char *key);   /* NULL if absent or not an object */
const jval *json_at(const jval *arr, int i);              /* NULL if out of range or not an array */
int json_len(const jval *arr);                            /* 0 if not an array */
const char *json_str(const jval *v, const char *fallback);
double json_num(const jval *v, double fallback);

#endif
