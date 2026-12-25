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
#include <math.h>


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


static int to_val(MYSQL_PSM_CONTEXT context, const struct wasm_slot *slot,
                  wasmtime_component_val_t *to)
{
  if (slot->sql == WASM_SQL_INTEGER)
    return integer_to_val(slot, context->cb->val_integer(context, slot->idx),
                          to);
  return real_to_val(slot, context->cb->val_double(context, slot->idx), to);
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
  }
  return wasm_report("a result of a type which is none of SQL");
}


int wasm_from_result(MYSQL_PSM_CONTEXT context,
                     const struct wasm_signature *signature,
                     const wasmtime_component_val_t *result)
{
  if (!signature->result_count)
    return 0;
  return store_val(context, signature->results, result);
}
