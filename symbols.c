// type for type checking
// contains builtin types and user defined types (typedefs, enums, unions,
// structs)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fail.h"
#include "symbols.h"
#include "types.h"

// TODO: handle partial definitions

// TODO: handle resizing symbol table
#define MAP_SIZE 256

char *symbol_repr[] = {
    [S_TYPEDEF] = "typedef", [S_GLOBAL] = "global",         [S_VAR] = "var",
    [S_PARAM] = "param",     [S_ENUM_CONST] = "enum const", [S_FUNC] = "func"};

typedef struct HashEntry {
  char *key;
  void *data;
  struct HashEntry *next; // chaining collisions
} HashEntry;

typedef struct {
  HashEntry *entries[MAP_SIZE];
} HashMap;

// sdbm hash algorithm
int hash_str(char *str) {
  int hash = 0;

  for (int i = 0; str[i]; i++) {
    hash = hash * 65599 + str[i];
  }

  return hash;
}

void add_entry(HashMap *map, char *key, void *data) {
  int hash = hash_str(key) % MAP_SIZE;

  // NULL if entry was empty before
  HashEntry *next = map->entries[hash];

  map->entries[hash] = malloc(sizeof(HashEntry));
  *map->entries[hash] =
      (HashEntry){.key = strdup(key), .data = data, .next = next};
}

// returns NULL if there is no entry
void *get_entry(HashMap *map, char *key) {
  int hash = hash_str(key) % MAP_SIZE;
  HashEntry *entry = map->entries[hash];

  while (entry != NULL) {
    if (!strcmp(entry->key, key)) {
      return entry->data;
    } else {
      entry = entry->next;
    }
  }

  return NULL;
}

// pops entry and returns data of the entry
void *pop_entry(HashMap *map, char *key) {
  int hash = hash_str(key) % MAP_SIZE;
  HashEntry **entry = &map->entries[hash];

  while (*entry != NULL) {
    if (!strcmp((*entry)->key, key)) {
      HashEntry *old = *entry;
      void *data = old->data;

      (*entry) = (*entry)->next;

      free(old->key);
      free(old);

      return old->data;
    } else {
      entry = &(*entry)->next;
    }
  }

  // *entry == NULL
  // couldn't find entry
  // this probably shouldn't happen
  FAIL;
  return NULL;
}

// scoping could instead be implemented as a stack of hash tables
typedef struct Scope {
  struct Scope *next;
  char *name;
} Scope;

typedef struct {
  HashMap *map;
  Scope *scope;
} SymbolTable;

SymbolTable symbol_table, tag_table;

void new_scope() {
  Scope *new_symbol_scope = malloc(sizeof(*new_symbol_scope));
  *new_symbol_scope = (Scope){.name = NULL, .next = symbol_table.scope};
  symbol_table.scope = new_symbol_scope;

  Scope *new_tag_scope = malloc(sizeof(*new_tag_scope));
  *new_tag_scope = (Scope){.name = NULL, .next = tag_table.scope};
  tag_table.scope = new_tag_scope;
}

void add_to_scope(SymbolTable *table, char *name) {
  Scope **scope = &table->scope;
  struct Scope *new = malloc(sizeof(*new));

  new->name = strdup(name);
  new->next = *scope;
  *scope = new;
}

// pop all definitions from this last scope
// free scope and def structs
void leave_scope(SymbolTable *table) {
  Scope **scope = &table->scope;

  while (1) {
    if ((*scope)->name == NULL) {
      struct Scope *old = *scope;
      *scope = (*scope)->next;
      free(old);
      break;
    }

    void *data = pop_entry(table->map, (*scope)->name);

    // leaks data
    // TODO: use refcounting for ast nodes and types
    free(data);

    struct Scope *old = *scope;
    *scope = (*scope)->next;
    free(old);
  }
}

// exit a scope
void exit_scope() {
  if (symbol_table.scope == NULL) {
    printf("Compiler error\n");
    FAIL;
  }

  leave_scope(&symbol_table);
  leave_scope(&tag_table);
}

// finds if name is in current scope
void *find_in_scope(char *name, SymbolTable *table) {
  if (table->scope == NULL) {
    return NULL;
  }

  Scope *scope = table->scope;

  while (scope->name != NULL) {
    if (!strcmp(name, scope->name)) {
      return get_entry(table->map, scope->name);
    }

    scope = scope->next;
  }

  return NULL;
}

// define a new symbol
// not for defining func/globals that have multiple declarations
// always returns pointer to new struct
// fails if already defined
struct Symbol *add_symbol(char *name) {
  if (symbol_table.scope) {
    if (find_in_scope(name, &symbol_table)) {
      printf("Semantic error: redefining %s in same scope\n", name);
      FAIL;
    }
  } else if (get_entry(symbol_table.map, name)) {
    printf("Semantic error: redefining %s\n", name);
    FAIL;
  }

  struct Symbol *symbol = calloc(1, sizeof(*symbol));

  add_entry(symbol_table.map, name, symbol);

  if (symbol_table.scope) {
    add_to_scope(&symbol_table, name);
  }

  return symbol;
}

// define global
// can return pointer to incomplete definition
// takes ownership of type
struct Global *add_global(char *name, struct Type *type) {
  // globals can only be defined outside of scope
  if (symbol_table.scope)
    FAIL;

  struct Symbol *entry = get_entry(symbol_table.map, name);

  if (entry) {
    if (entry->kind == S_GLOBAL) {
      if (type_eq(entry->global->type, type)) {
        free_type(type);
        return entry->global;
      } else {
        printf("Semantic error: redefining global with different type\n");
        FAIL;
      }
    }
  }

  struct Symbol *symbol = add_symbol(name);
  symbol->kind = S_GLOBAL;
  symbol->global = calloc(1, sizeof(*symbol->global));
  symbol->global->name = strdup(name);
  symbol->global->type = type;

  return symbol->global;
}

// add a local variable
// takes ownership of type
struct Var *add_local(char *name, struct Type *type) {
  struct Symbol *sym = add_symbol(name);
  sym->kind = S_VAR;
  sym->var = calloc(1, sizeof(*sym->var));
  sym->var->name = strdup(name);
  sym->var->type = type;
  return sym->var;
}

// define a new struct
// can return pointer to incomplete definition
struct Tag *add_tag(char *name) {
  // previous definition if it exists
  // if it is in an outer scope we shadow instead of completing
  if (tag_table.scope) {
    if (find_in_scope(name, &tag_table)) {
      printf("Semantic error: redefining %s in same scope\n", name);
      FAIL;
    }
  } else if (get_entry(tag_table.map, name)) {
    printf("Semantic error: redefining %s\n", name);
    FAIL;
  }

  struct Tag *tag = calloc(1, sizeof(*tag));
  
  add_entry(tag_table.map, name, tag);

  if (tag_table.scope) {
    add_to_scope(&tag_table, name);
  }

  return tag;
}

// define a new function
// can return pointer to incomplete definition
// takes ownership of sig
struct Func *add_func(char *name, struct FuncSig *sig) {
  // functions can only be defined outside of scope
  if (symbol_table.scope)
    FAIL;

  struct Symbol *entry = get_entry(symbol_table.map, name);

  if (entry) {
    if (entry->kind == S_FUNC) {
      if (func_sig_eq(entry->func->sig, sig)) {
        free_func_sig(sig);
        return entry->func;
      } else {
        printf(
            "Semantic error: Redefining function with different signature\n");
        FAIL;
      }
    } else {
      printf("Semantic error: Redefining symbol %s as function\n", name);
      FAIL;
    }
  }

  struct Symbol *symbol = add_symbol(name);
  symbol->kind = S_FUNC;
  symbol->func = calloc(1, sizeof(*symbol->func));
  symbol->func->name = strdup(name);
  symbol->func->sig = sig;

  return symbol->func;
}

void debug_symbol(struct Symbol *symbol) {
  if (symbol == NULL) {
    printf("NULL\n");
    return;
  }

  switch (symbol->kind) {
  case S_TYPEDEF:
    printf("Typedef: ");
    debug_type(symbol->type);
    break;
  case S_GLOBAL:
    printf("Global: ");
    debug_type(symbol->global->type);
    break;
  case S_VAR:
    printf("Variable: ");
    debug_type(symbol->var->type);
    break;
  case S_PARAM:
    printf("Param: ");
    debug_type(symbol->param->type);
    break;
  case S_FUNC:
    printf("Function: (");

    struct Param *param = symbol->func->sig->params;

    while (param != NULL) {
      debug_type(param->type);

      param = param->next;

      if (param) {
        printf(", ");
      }
    }

    printf(") -> ");
    debug_type(symbol->func->sig->ret);
    break;
  default:
    printf("[%s]", symbol_repr[symbol->kind]);
  }

  printf("\n");
}

int is_typedef(char *name) {
  struct Symbol *symbol = get_entry(symbol_table.map, name);

  return symbol && symbol->kind == S_TYPEDEF;
}
