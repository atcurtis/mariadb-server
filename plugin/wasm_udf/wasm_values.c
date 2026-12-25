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
  Values between SQL and a component, as wasm_bind() found them to fit
*/

#include "wasm_udf.h"
#include <mysqld_error.h>
#include <my_sys.h>
#include <m_ctype.h>
#include <mysql_com.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>


static int out_of_range(const struct wasm_slot *slot)
{
  my_printf_error(ER_WARN_DATA_OUT_OF_RANGE,
                  "Wasm: the value of parameter %s is out of the range of its "
                  "type in the component", MYF(0), slot->name);
  return 1;
}


static int integer_to_val(const struct wasm_slot *slot, longlong value,
                          wasmtime_component_val_t *to)
{
  /* A SQL value over the signed range; else value is the value itself */
  my_bool above= slot->is_unsigned && value < 0;

#define SIGNED_KIND(K, F, T) \
  case WASMTIME_COMPONENT_ ## K: \
    if (above || value != (longlong) (T) value) \
      return out_of_range(slot); \
    to->of.F= (T) value; \
    break;
#define UNSIGNED_KIND(K, F, T) \
  case WASMTIME_COMPONENT_ ## K: \
    if (above || value < 0 || value != (longlong) (T) value) \
      return out_of_range(slot); \
    to->of.F= (T) value; \
    break;

  switch (slot->kind) {
  case WASMTIME_COMPONENT_BOOL:
    to->of.boolean= value != 0;
    break;
  SIGNED_KIND(S8, s8, int8_t)
  SIGNED_KIND(S16, s16, int16_t)
  SIGNED_KIND(S32, s32, int32_t)
  SIGNED_KIND(S64, s64, int64_t)
  UNSIGNED_KIND(U8, u8, uint8_t)
  UNSIGNED_KIND(U16, u16, uint16_t)
  UNSIGNED_KIND(U32, u32, uint32_t)
  case WASMTIME_COMPONENT_U64:
    if (value < 0 && !above)
      return out_of_range(slot);
    to->of.u64= (uint64_t) value;
    break;
  }
#undef SIGNED_KIND
#undef UNSIGNED_KIND
  to->kind= slot->kind;
  return 0;
}


static int real_to_val(const struct wasm_slot *slot, double value,
                       wasmtime_component_val_t *to)
{
  if (slot->kind == WASMTIME_COMPONENT_F64)
    to->of.f64= value;
  else
  {
    to->of.f32= (float) value;
    if (!isfinite(to->of.f32))
      return out_of_range(slot);
  }
  to->kind= slot->kind;
  return 0;
}


/*
  Whether a text is UTF-8 as Rust takes it: no surrogates, no longer form
  than needed, nothing over U+10FFFF. Wasmtime ends the process on any other,
  and a utf8mb3 column can hold a surrogate.
*/
static my_bool valid_utf8(const char *text, size_t length)
{
  const uchar *s= (const uchar *) text, *end= s + length;
  while (s < end)
  {
    uint32 c= *s++;
    int more, i;
    static const uint32 least[]= { 0, 0x80, 0x800, 0x10000 };
    if (c < 0x80)
      continue;
    if (c >= 0xc0 && c < 0xe0)
      more= 1;
    else if (c >= 0xe0 && c < 0xf0)
      more= 2;
    else if (c >= 0xf0 && c < 0xf8)
      more= 3;
    else
      return 0;
    if (end - s < more)
      return 0;
    c&= 0x3f >> more;
    for (i= 0; i < more; i++, s++)
    {
      if ((*s & 0xc0) != 0x80)
        return 0;
      c= (c << 6) | (*s & 0x3f);
    }
    if (c < least[more] || c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff))
      return 0;
  }
  return 1;
}


/* Text in another character set; what is no character becomes ? */
static int convert(const char *text, size_t length,
                   const struct charset_info_st *cs, wasm_name_t *to)
{
  const uchar *pos= (const uchar *) text, *end= pos + length;
  char *utf8, *at;

  if (!(utf8= at= malloc(length / cs->mbminlen * 4 + 4)))
    return wasm_report("out of memory");
  while (pos < end)
  {
    my_wc_t wc;
    int res= my_ci_mb_wc(cs, &wc, pos, end);
    if (res > 0)
      pos+= res;
    else
      pos+= res < 0 && res > MY_CS_TOOSMALL ? -res : (int) cs->mbminlen;
    if (res <= 0 || wc > 0x10ffff || (wc >= 0xd800 && wc <= 0xdfff))
      wc= '?';
    if (wc < 0x80)
      *at++= (char) wc;
    else if (wc < 0x800)
    {
      *at++= (char) (0xC0 | (wc >> 6));
      *at++= (char) (0x80 | (wc & 0x3F));
    }
    else if (wc < 0x10000)
    {
      *at++= (char) (0xE0 | (wc >> 12));
      *at++= (char) (0x80 | ((wc >> 6) & 0x3F));
      *at++= (char) (0x80 | (wc & 0x3F));
    }
    else
    {
      *at++= (char) (0xF0 | (wc >> 18));
      *at++= (char) (0x80 | ((wc >> 12) & 0x3F));
      *at++= (char) (0x80 | ((wc >> 6) & 0x3F));
      *at++= (char) (0x80 | (wc & 0x3F));
    }
  }
  wasm_name_new(to, (size_t) (at - utf8), utf8);
  free(utf8);
  return 0;
}


static int string_to_val(MYSQL_PSM_CONTEXT context,
                         const struct wasm_slot *slot,
                         wasmtime_component_val_t *to)
{
  const struct charset_info_st *cs= NULL;
  size_t length= 0, i;
  const char *text= context->cb->val_string(context, slot->idx, &length, &cs);

  if (!text)
    return 1;
  if (slot->sql == WASM_SQL_BYTES)
  {
    if (length > WASM_MAX_BYTES)
      return wasm_report("parameter %s has %zu bytes, and a binary value can "
                         "have %d at most", slot->name, length,
                         WASM_MAX_BYTES);
    wasmtime_component_vallist_new_uninit(&to->of.list, length);
    for (i= 0; i < length; i++)
    {
      to->of.list.data[i].kind= WASMTIME_COMPONENT_U8;
      to->of.list.data[i].of.u8= (uint8_t) text[i];
    }
  }
  else
  {
    if (cs && strncmp(cs->cs_name.str, "utf8", 4) && cs != context->binary)
    {
      if (convert(text, length, cs, &to->of.string))
        return 1;
    }
    else if (valid_utf8(text, length))
      wasm_name_new(&to->of.string, length, text);
    else
      return wasm_report("parameter %s is not valid UTF-8", slot->name);
  }
  to->kind= slot->kind;
  return 0;
}


static int to_val(MYSQL_PSM_CONTEXT context, const struct wasm_slot *slot,
                  wasmtime_component_val_t *to)
{
  switch (slot->sql) {
  case WASM_SQL_INTEGER:
    return integer_to_val(slot, context->cb->val_integer(context, slot->idx),
                          to);
  case WASM_SQL_REAL:
    return real_to_val(slot, context->cb->val_double(context, slot->idx), to);
  default:
    return string_to_val(context, slot, to);
  }
}


int wasm_to_args(MYSQL_PSM_CONTEXT context,
                 const struct wasm_signature *signature,
                 wasmtime_component_val_t *args)
{
  int i;
  for (i= 0; i < signature->arg_count; i++)
  {
    const struct wasm_slot *slot= signature->args + i;
    int is_null= context->cb->val_null(context, slot->idx);
    if (is_null < 0)
      return 1;
    if (is_null && !slot->option)
      return wasm_report("parameter %s can not be NULL: it is no option in "
                         "the component", slot->name);
    if (slot->option)
    {
      wasmtime_component_val_t value;
      args[i].kind= WASMTIME_COMPONENT_OPTION;
      args[i].of.option= NULL;
      if (is_null)
        continue;
      memset(&value, 0, sizeof(value));
      if (to_val(context, slot, &value))
        return 1;
      args[i].of.option= wasmtime_component_val_new(&value);
    }
    else if (to_val(context, slot, args + i))
      return 1;
  }
  return 0;
}


static int store_bytes(MYSQL_PSM_CONTEXT context, int idx,
                       const wasmtime_component_vallist_t *list)
{
  char *bytes;
  size_t i;
  int failed;

  if (list->size > WASM_MAX_BYTES)
    return wasm_report("a result has %zu bytes, and a binary value can have "
                       "%d at most", list->size, WASM_MAX_BYTES);
  if (!(bytes= malloc(list->size + 1)))
    return wasm_report("out of memory");
  for (i= 0; i < list->size; i++)
    bytes[i]= (char) list->data[i].of.u8;
  failed= context->cb->store_string(context, idx, bytes, list->size,
                                    context->binary);
  free(bytes);
  return failed;
}


static int store_val(MYSQL_PSM_CONTEXT context, const struct wasm_slot *slot,
                     const wasmtime_component_val_t *value)
{
  const struct st_mysql_psmcallbacks *cb= context->cb;
  int idx= slot->idx;
  double real;

  if (value->kind == WASMTIME_COMPONENT_OPTION)
  {
    if (!value->of.option)
      return cb->store_null(context, idx);
    value= value->of.option;
  }
  switch (value->kind) {
  case WASMTIME_COMPONENT_BOOL:
    return cb->store_integer(context, idx, value->of.boolean ? 1 : 0, 0);
  case WASMTIME_COMPONENT_S8:
    return cb->store_integer(context, idx, value->of.s8, 0);
  case WASMTIME_COMPONENT_S16:
    return cb->store_integer(context, idx, value->of.s16, 0);
  case WASMTIME_COMPONENT_S32:
    return cb->store_integer(context, idx, value->of.s32, 0);
  case WASMTIME_COMPONENT_S64:
    return cb->store_integer(context, idx, value->of.s64, 0);
  case WASMTIME_COMPONENT_U8:
    return cb->store_integer(context, idx, value->of.u8, 1);
  case WASMTIME_COMPONENT_U16:
    return cb->store_integer(context, idx, value->of.u16, 1);
  case WASMTIME_COMPONENT_U32:
    return cb->store_integer(context, idx, value->of.u32, 1);
  case WASMTIME_COMPONENT_U64:
    return cb->store_integer(context, idx, (longlong) value->of.u64, 1);
  case WASMTIME_COMPONENT_F32:
  case WASMTIME_COMPONENT_F64:
    real= value->kind == WASMTIME_COMPONENT_F32 ? value->of.f32 :
          value->of.f64;
    if (!isfinite(real))
      return wasm_report("a result is infinite or not a number");
    return cb->store_double(context, idx, real, -1);
  case WASMTIME_COMPONENT_STRING:
    return cb->store_string(context, idx, value->of.string.data,
                            value->of.string.size, NULL);
  case WASMTIME_COMPONENT_LIST:
    return store_bytes(context, idx, &value->of.list);
  }
  return wasm_report("a result of a type which is none of SQL");
}


/* The error of a result<..., string>, as SIGNAL SQLSTATE '45000' does it */
static int store_error(MYSQL_PSM_CONTEXT context,
                       const wasmtime_component_val_t *error)
{
  char *message= strndup(error->of.string.data, error->of.string.size);
  if (!message)
    return wasm_report("out of memory");
  context->cb->set_error(context, ER_SIGNAL_EXCEPTION, "45000", message);
  free(message);
  return 1;
}


static int store_table(MYSQL_PSM_CONTEXT context,
                       const struct wasm_signature *signature,
                       const wasmtime_component_vallist_t *rows)
{
  const struct st_mysql_psmcallbacks *cb= context->cb;
  size_t row;
  int i;

  /* The server matches the names to the columns, and ignores the types */
  for (i= 0; i < signature->result_count; i++)
    if (cb->row_field(context, signature->results[i].name,
                      MYSQL_TYPE_LONG_BLOB, 0, 0))
      return 1;
  for (row= 0; row < rows->size; row++)
  {
    const wasmtime_component_valrecord_t *record= &rows->data[row].of.record;
    if (cb->row_prepare(context))
      return 1;
    for (i= 0; i < signature->result_count; i++)
      if (store_val(context, signature->results + i, &record->data[i].val))
        return 1;
    if (cb->row_send(context))
      return 1;
  }
  return cb->row_send_eof(context);
}


int wasm_from_result(MYSQL_PSM_CONTEXT context,
                     const struct wasm_signature *signature,
                     const wasmtime_component_val_t *result)
{
  int i;

  if (signature->fallible)
  {
    if (!result->of.result.is_ok)
      return store_error(context, result->of.result.val);
    result= result->of.result.val;
  }
  if (signature->table)
    return store_table(context, signature, &result->of.list);
  if (!signature->tuple)
    return signature->result_count &&
           store_val(context, signature->results, result);
  for (i= 0; i < signature->result_count; i++)
    if (store_val(context, signature->results + i, result->of.tuple.data + i))
      return 1;
  return 0;
}
