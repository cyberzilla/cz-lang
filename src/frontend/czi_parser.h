#ifndef CZ_FRONTEND_CZI_PARSER_H
#define CZ_FRONTEND_CZI_PARSER_H

#include "../common/arena.h"
#include "../common/diag.h"
#include "../common/str.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum CziValKind {
    CZI_VAL_STRING = 0,
    CZI_VAL_INT,
    CZI_VAL_FLOAT,
    CZI_VAL_BOOL,
    CZI_VAL_COLOR,
    CZI_VAL_IDENT
} CziValKind;

typedef struct CziProp {
    StrView name;
    CziValKind kind;
    SourceSpan span;
    StrView str_val;
    int64_t int_val;
    double float_val;
    bool bool_val;
    uint32_t color_rgba; /* 0xAARRGGBB (6-digit #RRGGBB defaults alpha to 0xFF; low 24 bits = 0xRRGGBB) */
} CziProp;

typedef struct CziNode CziNode;

struct CziNode {
    StrView kind;       /* column, row, label, button, or component name */
    StrView id;         /* empty if no id: prop */
    int32_t widget_id;  /* deterministic index >= 0 if id present or interactive */
    SourceSpan span;
    CziProp *props;
    size_t prop_count;
    CziNode **children;
    size_t child_count;
};

typedef struct CziDecl {
    bool is_component;  /* false = window, true = component */
    StrView name;
    SourceSpan span;
    CziProp *props;
    size_t prop_count;
    CziNode **children;
    size_t child_count;
} CziDecl;

typedef struct CziDoc {
    StrView file_path;
    StrView source_text;
    CziDecl **decls;
    size_t decl_count;
    CziNode **widgets_by_id; /* flat table of nodes with an id: */
    size_t widget_count;
} CziDoc;

bool parse_czi(
    StrView file_path,
    StrView source_text,
    Arena *arena,
    DiagList *diags,
    CziDoc *out_doc
);

void czi_print(const CziDoc *doc, StrBuf *out);

const CziProp *czi_find_prop(const CziProp *props, size_t count, const char *name);
const CziNode *czi_find_widget(const CziDoc *doc, StrView win_name, StrView widget_id);

#endif /* CZ_FRONTEND_CZI_PARSER_H */
