#ifndef LB_SH_H
#define LB_SH_H

#include "internal.h"

typedef enum {
    TOK_WORD = 1,
    TOK_PIPE,
    TOK_IN,
    TOK_OUT,
    TOK_APPEND,
    TOK_ERR,
    TOK_ERR_APPEND,
    TOK_ERR_TO_OUT,
    TOK_SEMI,
    TOK_AND,
    TOK_OR,
    TOK_NL,
    TOK_LBRACE,
    TOK_RBRACE,
    TOK_LPAREN,
    TOK_RPAREN,
    TOK_AMP,
    TOK_DSEMI,
    TOK_HDOC,
    TOK_HDOC_STRIP,
    TOK_HSTR, /* <<< here-string */
    TOK_AND_OUT, /* &> file / >& file (both stdout+stderr) */
    TOK_DUP,
    TOK_FD,
    TOK_END
} lb_tok_kind;

typedef struct {
    lb_tok_kind kind;
    char *text;
    unsigned char *quoted; /* 0 unquoted, 1 single/escaped, 2 double-quoted */
    char *extra;
} lb_tok_t;

typedef struct {
    lb_tok_t *toks;
    int n;
    int cap;
} lb_toklist_t;

int lb_lex(const char *line, lb_toklist_t *out, char *err, size_t errn);
void lb_toklist_free(lb_toklist_t *list);

typedef enum {
    RD_IN,
    RD_OUT,
    RD_APPEND,
    RD_ERR,
    RD_ERR_APPEND,
    RD_ERR_TO_OUT,
    RD_AND_OUT, /* &> / >& file: stdout+stderr to same file */
    RD_HDOC,
    RD_HSTR, /* <<< word — expand via target+quoted, then feed as stdin */
    RD_DUP,
    RD_FD
} lb_rd_kind;

typedef struct lb_stmt lb_stmt_t;

typedef struct {
    lb_rd_kind kind;
    char *target;
    unsigned char *quoted;
    char *hdoc;
    int hdoc_expand;
    int hdoc_strip;
    int dup_to;
} lb_redir_t;

typedef struct {
    char **argv_raw;
    unsigned char **quoted;
    int argc;
    lb_redir_t *rds;
    int nrd;
    lb_stmt_t *compound;
} lb_cmd_t;

typedef struct {
    lb_cmd_t *cmds;
    int ncmd;
    int bang;
} lb_pipeline_t;

typedef enum {
    CONN_SEQ = 0,
    CONN_AND,
    CONN_OR
} lb_conn_t;

typedef struct lb_list lb_list_t;

typedef enum {
    ST_PIPE,
    ST_IF,
    ST_FOR,
    ST_WHILE,
    ST_FUNC,
    ST_CASE,
    ST_UNTIL,
    ST_GROUP,
    ST_SUBSH,
    ST_ARITH
} lb_stmt_kind;

typedef struct {
    char **pats;
    unsigned char **pq;
    int npat;
    lb_list_t *body;
} lb_casearm_t;

struct lb_list {
    lb_stmt_t **items;
    lb_conn_t *conns;
    int n;
};

struct lb_stmt {
    lb_stmt_kind kind;
    lb_pipeline_t pipe;
    lb_list_t *cond;
    lb_list_t *body;
    lb_list_t *els;
    lb_list_t **elif_cond;
    lb_list_t **elif_body;
    int nelif;
    char *name;
    char **words;
    unsigned char **wquoted;
    int nwords;
    int bang;
    int background;
    int for_args;
    char *case_word;
    unsigned char *case_quoted;
    lb_casearm_t *arms;
    int narms;
    lb_redir_t *rds;
    int nrd;
};

typedef lb_list_t lb_script_t;

int lb_parse(const lb_toklist_t *toks, lb_script_t *out, char *err, size_t errn);
void lb_script_free(lb_script_t *s);
void lb_pipeline_free(lb_pipeline_t *p);
lb_list_t *lb_list_clone(const lb_list_t *src);
void lb_list_free(lb_list_t *s);
int lb_exec_list(lb_ctx_t *ctx, lb_list_t *list);
int lb_cmdsubst(lb_ctx_t *ctx, const char *src, char **out);

int lb_expand_word(lb_ctx_t *ctx, const char *text, const unsigned char *quoted,
                   char ***outv, int *outn, int *outcap);
int lb_expand_assign(lb_ctx_t *ctx, const char *text, const unsigned char *quoted, char **out);
char *lb_expand_hdoc(lb_ctx_t *ctx, const char *text);
/* Expand with the word's quote mask (no IFS field split). Caller frees. */
char *lb_expand_quoted(lb_ctx_t *ctx, const char *text, const unsigned char *quoted);

int lb_glob_match(const char *pat, const unsigned char *quoted, const char *name);
int lb_pat_match(const char *pat, const char *name);

int lb_exec_pipeline(lb_ctx_t *ctx, lb_pipeline_t *pl);
int lb_arith_eval(lb_ctx_t *ctx, const char *expr, long *out);

#endif
