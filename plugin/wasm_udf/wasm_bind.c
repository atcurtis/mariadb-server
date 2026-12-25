/*
  Copyright (c) 2007-2026 Antony T Curtis

  This program is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation; version 2 of the License.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program; if not, write to the Free Software
  Foundation, Inc., 31 Milk Street, # 960789, Boston, MA 02196 USA
*/

/*
  The types of a routine's declaration in SQL against those of a function of
  a component in WIT, and how the values go across
*/

#include "wasm_udf.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* WASMTIME_COMPONENT_VALTYPE_xxx to WASMTIME_COMPONENT_xxx and its name */
static const struct { uint8_t type, kind; const char *name; } kinds[]=
{
  { WASMTIME_COMPONENT_VALTYPE_BOOL, WASMTIME_COMPONENT_BOOL, "bool" },
  { WASMTIME_COMPONENT_VALTYPE_S8, WASMTIME_COMPONENT_S8, "s8" },
  { WASMTIME_COMPONENT_VALTYPE_S16, WASMTIME_COMPONENT_S16, "s16" },
  { WASMTIME_COMPONENT_VALTYPE_S32, WASMTIME_COMPONENT_S32, "s32" },
  { WASMTIME_COMPONENT_VALTYPE_S64, WASMTIME_COMPONENT_S64, "s64" },
  { WASMTIME_COMPONENT_VALTYPE_U8, WASMTIME_COMPONENT_U8, "u8" },
  { WASMTIME_COMPONENT_VALTYPE_U16, WASMTIME_COMPONENT_U16, "u16" },
  { WASMTIME_COMPONENT_VALTYPE_U32, WASMTIME_COMPONENT_U32, "u32" },
  { WASMTIME_COMPONENT_VALTYPE_U64, WASMTIME_COMPONENT_U64, "u64" },
  { WASMTIME_COMPONENT_VALTYPE_F32, WASMTIME_COMPONENT_F32, "f32" },
  { WASMTIME_COMPONENT_VALTYPE_F64, WASMTIME_COMPONENT_F64, "f64" },
  { WASMTIME_COMPONENT_VALTYPE_STRING, WASMTIME_COMPONENT_STRING, "string" }
};


static const char *kind_name(uint8_t kind)
{
  size_t i;
  for (i= 0; i < array_elements(kinds); i++)
    if (kinds[i].kind == kind)
      return kinds[i].name;
  return "list<u8>";
}


/*
  The kind and option of a slot from its WIT type; non-zero if it is a type
  no SQL value goes to
*/
static int slot_kind(const wasmtime_component_valtype_t *type,
                     struct wasm_slot *slot)
{
  size_t i;
  if (type->kind == WASMTIME_COMPONENT_VALTYPE_OPTION && !slot->option)
  {
    wasmtime_component_valtype_t inner;
    int failed;
    slot->option= 1;
    wasmtime_component_option_type_ty(type->of.option, &inner);
    failed= slot_kind(&inner, slot);
    wasmtime_component_valtype_delete(&inner);
    return failed;
  }
  if (type->kind == WASMTIME_COMPONENT_VALTYPE_LIST)
  {
    wasmtime_component_valtype_t inner;
    uint8_t kind;
    wasmtime_component_list_type_element(type->of.list, &inner);
    kind= inner.kind;
    wasmtime_component_valtype_delete(&inner);
    slot->kind= WASMTIME_COMPONENT_LIST;
    return kind != WASMTIME_COMPONENT_VALTYPE_U8;
  }
  for (i= 0; i < array_elements(kinds); i++)
    if (kinds[i].type == type->kind)
    {
      slot->kind= kinds[i].kind;
      return 0;
    }
  return 1;
}


static my_bool is_word(const char *type, size_t length, const char *word)
{
  size_t n= strlen(word);
  return length >= n && !strncasecmp(type, word, n) &&
         (length == n || type[n] == '(' || type[n] == ' ');
}


static my_bool is_any(const char *type, size_t length,
                      const char *const *words)
{
  for (; *words; words++)
    if (is_word(type, length, *words))
      return 1;
  return 0;
}


/* From the type as SHOW CREATE writes it */
static void slot_sql(const struct st_mysql_psm_param *param,
                     struct wasm_slot *slot)
{
  static const char *const integers[]=
  { "tinyint", "smallint", "mediumint", "int", "integer", "bigint", "year",
    "bit", NULL };
  static const char *const reals[]= { "float", "double", "real", NULL };
  static const char *const bytes[]=
  { "binary", "varbinary", "tinyblob", "blob", "mediumblob", "longblob",
    "vector", "geometry", "point", "linestring", "polygon", "multipoint",
    "multilinestring", "multipolygon", "geometrycollection", NULL };
  const char *type= param->type;
  size_t length= param->type_length, i;

  if (is_any(type, length, integers))
    slot->sql= WASM_SQL_INTEGER;
  else if (is_any(type, length, reals))
    slot->sql= WASM_SQL_REAL;
  else if (is_any(type, length, bytes))
    slot->sql= WASM_SQL_BYTES;
  else
    slot->sql= WASM_SQL_TEXT;
  slot->is_tinyint= is_word(type, length, "tinyint");
  slot->is_unsigned= is_word(type, length, "bit");
  if (slot->sql == WASM_SQL_INTEGER)
    for (i= 0; i + 8 <= length; i++)
      if (!strncasecmp(type + i, "unsigned", 8))
        slot->is_unsigned= 1;
}


static my_bool slot_fits(const struct wasm_slot *slot)
{
  if (slot->sql == WASM_SQL_ANY)
    return 1;
  switch (slot->kind) {
  case WASMTIME_COMPONENT_BOOL:
    return slot->is_tinyint;
  case WASMTIME_COMPONENT_F32:
  case WASMTIME_COMPONENT_F64:
    return slot->sql == WASM_SQL_REAL;
  case WASMTIME_COMPONENT_STRING:
    return slot->sql == WASM_SQL_TEXT;
  case WASMTIME_COMPONENT_LIST:
    return slot->sql == WASM_SQL_BYTES;
  default:
    return slot->sql == WASM_SQL_INTEGER;
  }
}


/* One value of the declaration and the type it meets */
static int bind_slot(const char *name,
                     const struct st_mysql_psm_param *param, int idx,
                     const wasmtime_component_valtype_t *type,
                     struct wasm_slot *slot)
{
  const char *what;
  memset(slot, 0, sizeof(*slot));
  slot->idx= idx;
  if (!(slot->name= strndup(param->name, param->name_length)))
    return wasm_report("out of memory");
  what= *slot->name ? "parameter " : "the result";
  slot_sql(param, slot);
  if (slot_kind(type, slot))
    return wasm_report("%s: %s%s: the component's type is none for a value "
                       "of SQL", name, what, slot->name);
  if (!slot_fits(slot))
    return wasm_report("%s: %s%s is %.*s, and %s in the component", name,
                       what, slot->name, (int) param->type_length,
                       param->type, kind_name(slot->kind));
  return 0;
}


static int bind_args(const wasmtime_component_func_type_t *type,
                     const char *name,
                     const struct st_mysql_psm_param *params, int param_count,
                     struct wasm_signature *to)
{
  size_t count= wasmtime_component_func_type_param_count(type);
  int i, wanted= 0;

  for (i= 0; i < param_count; i++)
    if (params[i].mode == MYSQL_PSM_PARAM_IN ||
        params[i].mode == MYSQL_PSM_PARAM_INOUT)
      wanted++;
  if (count != (size_t) wanted)
    return wasm_report("%s has %d parameters, and %zu in the component", name,
                       wanted, count);
  for (i= 0; i < param_count; i++)
  {
    wasmtime_component_valtype_t arg;
    const char *arg_name;
    size_t length;
    int failed;
    if (params[i].mode != MYSQL_PSM_PARAM_IN &&
        params[i].mode != MYSQL_PSM_PARAM_INOUT)
      continue;
    if (!wasmtime_component_func_type_param_nth(type, (size_t) to->arg_count,
                                                &arg_name, &length, &arg))
      return wasm_report("%s: no such parameter", name);
    failed= bind_slot(name, params + i, i, &arg,
                      to->args + to->arg_count++);
    wasmtime_component_valtype_delete(&arg);
    if (failed)
      return 1;
  }
  return 0;
}


/* The columns of a table are the fields of the records of a list */
static int bind_table(const wasmtime_component_valtype_t *type,
                      const char *name, struct wasm_signature *to)
{
  wasmtime_component_valtype_t record;
  size_t i, count;
  int failed= 0;

  if (type->kind != WASMTIME_COMPONENT_VALTYPE_LIST)
    return wasm_report("%s gives no list of records for a table", name);
  wasmtime_component_list_type_element(type->of.list, &record);
  if (record.kind != WASMTIME_COMPONENT_VALTYPE_RECORD)
  {
    wasmtime_component_valtype_delete(&record);
    return wasm_report("%s gives no list of records for a table", name);
  }
  count= wasmtime_component_record_type_field_count(record.of.record);
  free(to->results);
  if (!(to->results= calloc(count + 1, sizeof(*to->results))))
    failed= wasm_report("out of memory");
  for (i= 0; !failed && i < count; i++)
  {
    struct wasm_slot *slot= to->results + i;
    wasmtime_component_valtype_t field;
    const char *field_name;
    size_t length;
    char *c;
    if (!wasmtime_component_record_type_field_nth(record.of.record, i,
                                                  &field_name, &length,
                                                  &field))
      break;
    slot->sql= WASM_SQL_ANY;
    to->result_count++;
    if (!(slot->name= strndup(field_name, length)))
      failed= wasm_report("out of memory");
    else if (slot_kind(&field, slot))
      failed= wasm_report("%s: field %s: the component's type is none for a "
                          "value of SQL", name, slot->name);
    else
      /* WIT has names-like-this, and SQL names_like_this */
      for (c= slot->name; *c; c++)
        if (*c == '-')
          *c= '_';
    wasmtime_component_valtype_delete(&field);
  }
  wasmtime_component_valtype_delete(&record);
  return failed;
}


/* type is what the function gives, NULL for nothing */
static int bind_values(const wasmtime_component_valtype_t *type,
                       const char *name,
                       const struct st_mysql_psm_param *params,
                       int param_count, struct wasm_signature *to)
{
  int i, wanted= 0, returned= -1;

  for (i= 0; i < param_count; i++)
    if (params[i].mode != MYSQL_PSM_PARAM_IN)
    {
      wanted++;
      if (params[i].mode == MYSQL_PSM_PARAM_RETURN)
        returned= i;
    }
  if (!wanted && type)
    return wasm_report("%s has a result in the component, and none in SQL",
                       name);
  if (wanted && !type)
    return wasm_report("%s has no result in the component", name);
  if (!wanted)
    return 0;
  if (returned >= 0 &&
      is_word(params[returned].type, params[returned].type_length, "table"))
  {
    if (wanted > 1)
      return wasm_report("%s: a table function can have no OUT parameters",
                         name);
    to->table= 1;
    return bind_table(type, name, to);
  }
  if (wanted == 1)
  {
    for (i= 0; params[i].mode == MYSQL_PSM_PARAM_IN; i++) {}
    to->result_count= 1;
    return bind_slot(name, params + i, i == returned ? -1 : i, type,
                     to->results);
  }

  /* A function's value first, though its entry comes last */
  to->tuple= 1;
  if (type->kind != WASMTIME_COMPONENT_VALTYPE_TUPLE ||
      wasmtime_component_tuple_type_types_count(type->of.tuple) !=
        (size_t) wanted)
    return wasm_report("%s has %d results, and no tuple of as many in the "
                       "component", name, wanted);
  for (i= returned >= 0 ? -1 : 0; i < param_count; i++)
  {
    wasmtime_component_valtype_t part;
    int at= i < 0 ? returned : i, failed;
    if (i == returned || params[at].mode == MYSQL_PSM_PARAM_IN)
      continue;
    if (!wasmtime_component_tuple_type_types_nth(type->of.tuple,
                                                 (size_t) to->result_count,
                                                 &part))
      return wasm_report("%s: no such result", name);
    failed= bind_slot(name, params + at, i, &part,
                      to->results + to->result_count++);
    wasmtime_component_valtype_delete(&part);
    if (failed)
      return 1;
  }
  return 0;
}


/* The same, but type can be a result which can be an error */
static int bind_results(const wasmtime_component_valtype_t *type,
                        const char *name,
                        const struct st_mysql_psm_param *params,
                        int param_count, struct wasm_signature *to)
{
  wasmtime_component_valtype_t part;
  int failed;

  if (!type || type->kind != WASMTIME_COMPONENT_VALTYPE_RESULT)
    return bind_values(type, name, params, param_count, to);
  to->fallible= 1;
  failed= !wasmtime_component_result_type_err(type->of.result, &part);
  if (!failed)
  {
    failed= part.kind != WASMTIME_COMPONENT_VALTYPE_STRING;
    wasmtime_component_valtype_delete(&part);
  }
  if (failed)
    return wasm_report("%s: the error of its result is no string", name);
  if (!wasmtime_component_result_type_ok(type->of.result, &part))
    return bind_values(NULL, name, params, param_count, to);
  failed= bind_values(&part, name, params, param_count, to);
  wasmtime_component_valtype_delete(&part);
  return failed;
}


wasmtime_component_func_type_t *
wasm_export(const wasmtime_component_type_t *type, const char *name,
            size_t name_length, int *other)
{
  wasmtime_component_item_t item;
  wasmtime_component_func_type_t *func= NULL;
#ifdef WASMTIME_EXTERN_ITEMS
  wasmtime_component_extern_t *export;
  *other= 0;
  if (!wasmtime_component_type_export_get(type, wasm_engine, name,
                                          name_length, &export))
    return NULL;
  wasmtime_component_extern_type(export, &item);
  wasmtime_component_extern_delete(export);
#else
  *other= 0;
  if (!wasmtime_component_type_export_get(type, wasm_engine, name,
                                          name_length, &item))
    return NULL;
#endif
  if (item.kind == WASMTIME_COMPONENT_ITEM_COMPONENT_FUNC)
    func= wasmtime_component_func_type_clone(item.of.component_func);
  else
    *other= 1;
  wasmtime_component_item_delete(&item);
  return func;
}


/* Whether export nth is a function, with its name; -1 if there is none */
static int function_nth(const wasmtime_component_type_t *type, size_t nth,
                        const char **name, size_t *length)
{
  wasmtime_component_item_t item;
  int is_function;
#ifdef WASMTIME_EXTERN_ITEMS
  wasmtime_component_extern_t *export;
  if (!wasmtime_component_type_export_nth(type, wasm_engine, nth, name,
                                          length, &export))
    return -1;
  wasmtime_component_extern_type(export, &item);
  wasmtime_component_extern_delete(export);
#else
  if (!wasmtime_component_type_export_nth(type, wasm_engine, nth, name,
                                          length, &item))
    return -1;
#endif
  is_function= item.kind == WASMTIME_COMPONENT_ITEM_COMPONENT_FUNC;
  wasmtime_component_item_delete(&item);
  return is_function;
}


char *wasm_only_function(const wasmtime_component_type_t *type)
{
  char *found= NULL;
  const char *name;
  size_t i, length;
  int is_function, count= 0;

  for (i= 0; (is_function= function_nth(type, i, &name, &length)) >= 0; i++)
    if (is_function && !count++ && !(found= strndup(name, length)))
    {
      wasm_report("out of memory");
      return NULL;
    }
  if (count == 1)
    return found;
  free(found);
  wasm_report("the component exports %d functions, and the code of a routine "
              "must export one", count);
  return NULL;
}


int wasm_bind(const wasmtime_component_func_type_t *type, const char *name,
              const struct st_mysql_psm_param *params, int param_count,
              struct wasm_signature *to)
{
  wasmtime_component_valtype_t result;
  int failed;

  memset(to, 0, sizeof(*to));
  to->args= calloc((size_t) param_count + 1, sizeof(*to->args));
  to->results= calloc((size_t) param_count + 1, sizeof(*to->results));
  if (!to->args || !to->results)
    failed= wasm_report("out of memory");
  else if (!(failed= bind_args(type, name, params, param_count, to)))
  {
    to->returns= wasmtime_component_func_type_result(type, &result) ? 1 : 0;
    failed= bind_results(to->returns ? &result : NULL, name, params,
                         param_count, to);
    if (to->returns)
      wasmtime_component_valtype_delete(&result);
  }
  if (failed)
    wasm_signature_free(to);
  return failed;
}


void wasm_signature_free(struct wasm_signature *signature)
{
  int i;
  for (i= 0; i < signature->arg_count; i++)
    free(signature->args[i].name);
  for (i= 0; i < signature->result_count; i++)
    free(signature->results[i].name);
  free(signature->args);
  free(signature->results);
  memset(signature, 0, sizeof(*signature));
}
