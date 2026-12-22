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
  Values of SQL as values of JavaScript, and back.

  From SQL a value comes as text, as val_string() and the text protocol
  give it, or as a number from val_integer() and val_double(). Integers
  are a Number while it holds them exactly, else what the integer type of
  the options says; DECIMAL is a String unless the options say Number;
  DATE, DATETIME and TIMESTAMP are a Date at that instant in the session's
  time zone; TIME is a String, YEAR a Number; BIT a Number, or a BigInt
  above 2^53-1; JSON what JSON.parse() makes of it; SET a Set; text a
  String; bytes, the binary character set, a Uint8Array.

  To SQL a value goes by the type it is stored in. Numbers round as
  Math.round() does into an integer, and Infinity or NaN is an error. A
  BigInt goes as its digits, so the field checks its range. A Date is the
  time at its instant in the session's time zone. JSON is what
  JSON.stringify() makes, without a Date or a BigInt in it. A Set is its
  members with commas between them, bytes are copied as they are, and
  other objects go to a text type as JSON.
*/

#include "quickjs_udf.h"
#include <m_ctype.h>
#include <mysql_com.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* Integers JavaScript's Number holds exactly */
#define MAX_SAFE_INTEGER 9007199254740991LL
/* The number of the binary character set */
#define BINARY_CHARSET 63

const struct js_options js_default_options=
{ JS_INT_UNSAFE_STRING, JS_DEC_STRING };


static int starts(const char *type, size_t length, const char *word)
{
  size_t n= strlen(word);
  return length >= n && !strncasecmp(type, word, n) &&
         (length == n || type[n] == '(' || type[n] == ' ');
}


void js_type_of(const char *type, size_t length, struct js_type *to)
{
  size_t i;
  to->category= JS_CAT_UNKNOWN;
  to->flags= 0;
  if (!length)
    return;
  if (starts(type, length, "tinyint") || starts(type, length, "smallint") ||
      starts(type, length, "mediumint") || starts(type, length, "int") ||
      starts(type, length, "integer") || starts(type, length, "bigint") ||
      starts(type, length, "year"))
    to->category= JS_CAT_INTEGER;
  else if (starts(type, length, "bit"))
  {
    to->category= JS_CAT_INTEGER;
    to->flags|= JS_TYPE_BIT | JS_TYPE_UNSIGNED;
  }
  else if (starts(type, length, "decimal") || starts(type, length, "numeric"))
  {
    to->category= JS_CAT_REAL;
    to->flags|= JS_TYPE_DECIMAL;
  }
  else if (starts(type, length, "float") || starts(type, length, "double") ||
           starts(type, length, "real"))
    to->category= JS_CAT_REAL;
  else if (starts(type, length, "date") || starts(type, length, "datetime") ||
           starts(type, length, "timestamp"))
    to->category= JS_CAT_DATE;
  else if (starts(type, length, "time"))
    to->category= JS_CAT_TIME;
  else
  {
    to->category= JS_CAT_TEXT;
    if (starts(type, length, "json"))
      to->flags|= JS_TYPE_JSON;
    else if (starts(type, length, "set"))
      to->flags|= JS_TYPE_SET;
  }
  for (i= 0; i + 8 <= length; i++)
    if (!strncasecmp(type + i, "unsigned", 8))
      to->flags|= JS_TYPE_UNSIGNED;
}


/* The category of a field type, for a parameter without a type text */
static int category_of(int field_type)
{
  switch (field_type) {
  case MYSQL_TYPE_TINY: case MYSQL_TYPE_SHORT: case MYSQL_TYPE_INT24:
  case MYSQL_TYPE_LONG: case MYSQL_TYPE_LONGLONG: case MYSQL_TYPE_YEAR:
  case MYSQL_TYPE_BIT:
    return JS_CAT_INTEGER;
  case MYSQL_TYPE_FLOAT: case MYSQL_TYPE_DOUBLE: case MYSQL_TYPE_DECIMAL:
  case MYSQL_TYPE_NEWDECIMAL:
    return JS_CAT_REAL;
  case MYSQL_TYPE_DATE: case MYSQL_TYPE_NEWDATE: case MYSQL_TYPE_DATETIME:
  case MYSQL_TYPE_DATETIME2: case MYSQL_TYPE_TIMESTAMP:
  case MYSQL_TYPE_TIMESTAMP2:
    return JS_CAT_DATE;
  case MYSQL_TYPE_TIME: case MYSQL_TYPE_TIME2:
    return JS_CAT_TIME;
  case -1:
    return JS_CAT_UNKNOWN;
  default:
    return JS_CAT_TEXT;
  }
}


/* A helper of the prelude, by its name, called with one argument */
static JSValue helper(JSContext *ctx, const char *name, JSValueConst arg)
{
  struct js_context *data= (struct js_context *) JS_GetContextOpaque(ctx);
  JSValue function= JS_GetPropertyStr(ctx, data->internal, name), value;
  if (JS_IsException(function))
    return function;
  value= JS_Call(ctx, function, JS_UNDEFINED, 1, &arg);
  JS_FreeValue(ctx, function);
  return value;
}


JSValue js_helper(JSContext *ctx, const char *name, JSValueConst arg)
{
  return helper(ctx, name, arg);
}


JSValue js_new_string(JSContext *ctx, const char *str, size_t length,
                      const struct charset_info_st *cs)
{
  const uchar *pos= (const uchar *) str, *end= pos + length;
  char *text, *to;
  JSValue value;

  if (!cs || !strncmp(cs->cs_name.str, "utf8", 4))
    return JS_NewStringLen(ctx, str, length);
  if (!(text= to= (char *) malloc(length / cs->mbminlen * 4 + 1)))
    return JS_ThrowOutOfMemory(ctx);
  while (pos < end)
  {
    my_wc_t wc;
    int res= my_ci_mb_wc(cs, &wc, pos, end);
    if (res > 0)
      pos+= res;
    else
    {
      wc= '?';
      pos+= res < 0 && res > MY_CS_TOOSMALL ? -res : (int) cs->mbminlen;
    }
    if (wc < 0x80)
      *to++= (char) wc;
    else if (wc < 0x800)
    {
      *to++= (char) (0xC0 | (wc >> 6));
      *to++= (char) (0x80 | (wc & 0x3F));
    }
    else if (wc < 0x10000)
    {
      *to++= (char) (0xE0 | (wc >> 12));
      *to++= (char) (0x80 | ((wc >> 6) & 0x3F));
      *to++= (char) (0x80 | (wc & 0x3F));
    }
    else
    {
      *to++= (char) (0xF0 | (wc >> 18));
      *to++= (char) (0x80 | ((wc >> 12) & 0x3F));
      *to++= (char) (0x80 | ((wc >> 6) & 0x3F));
      *to++= (char) (0x80 | (wc & 0x3F));
    }
  }
  value= JS_NewStringLen(ctx, text, (size_t) (to - text));
  free(text);
  return value;
}


/* An integer by the integer type of the options */
static JSValue integer_value(JSContext *ctx, long long nr, int is_unsigned,
                             const struct js_options *options)
{
  char text[24];
  int safe= is_unsigned ? (unsigned long long) nr <=
                          (unsigned long long) MAX_SAFE_INTEGER
                        : nr >= -MAX_SAFE_INTEGER && nr <= MAX_SAFE_INTEGER;

  switch (options->integer_type) {
  case JS_INT_BIGINT:
    break;
  case JS_INT_STRING:
    goto string;
  case JS_INT_UNSAFE_BIGINT:
    if (safe)
      return JS_NewInt64(ctx, nr);
    break;
  default:
    if (safe)
      return JS_NewInt64(ctx, nr);
    goto string;
  }
  return is_unsigned ? JS_NewBigUint64(ctx, (uint64_t) nr)
                     : JS_NewBigInt64(ctx, nr);
string:
  snprintf(text, sizeof(text), is_unsigned ? "%llu" : "%lld", nr);
  return JS_NewString(ctx, text);
}


JSValue js_from_integer(JSContext *ctx, long long nr, int is_unsigned,
                        const struct js_options *options)
{
  return integer_value(ctx, nr, is_unsigned, options);
}


int js_bigint_bits(JSContext *ctx, JSValueConst value, long long *bits,
                   int *is_unsigned)
{
  int64_t low;
  JSValue back;
  int same;

  /* The low 64 bits; the BigInt is them if one made of them is equal */
  if (JS_ToBigInt64(ctx, &low, value))
    return -1;
  back= JS_NewBigInt64(ctx, low);
  same= JS_StrictEq(ctx, back, value);
  JS_FreeValue(ctx, back);
  *bits= (long long) low;
  *is_unsigned= 0;
  if (same)
    return 0;
  back= JS_NewBigUint64(ctx, (uint64_t) low);
  same= JS_StrictEq(ctx, back, value);
  JS_FreeValue(ctx, back);
  *is_unsigned= 1;
  return same ? 0 : 1;
}


/* BIT, an unsigned number: a Number while it is exact, else a BigInt */
static JSValue bit_value(JSContext *ctx, unsigned long long nr)
{
  return nr <= (unsigned long long) MAX_SAFE_INTEGER ?
         JS_NewInt64(ctx, (long long) nr) : JS_NewBigUint64(ctx, nr);
}


JSValue js_from_time(JSContext *ctx, MYSQL_PSM_CONTEXT context,
                     const MYSQL_TIME *ltime)
{
  long long seconds;
  unsigned long microseconds;

  if (ltime->time_type == MYSQL_TIMESTAMP_TIME)
  {
    char text[40];
    int length= snprintf(text, sizeof(text), "%s%02u:%02u:%02u",
                         ltime->neg ? "-" : "",
                         ltime->day * 24 + ltime->hour, ltime->minute,
                         ltime->second);
    if (ltime->second_part)
      snprintf(text + length, sizeof(text) - length, ".%06lu",
               (unsigned long) ltime->second_part);
    return JS_NewString(ctx, text);
  }
  /* A zero date, or one which is no instant, is null */
  if (context->cb->time_to_seconds(context, ltime, &seconds, &microseconds))
    return JS_NULL;
  return JS_NewDate(ctx, (double) seconds * 1000.0 + microseconds / 1000);
}


/* "YYYY-MM-DD[ hh:mm:ss[.ffffff]]", as the server writes a date as text */
static int parse_time(const char *str, size_t length, MYSQL_TIME *ltime)
{
  char text[48];
  const char *dot;
  unsigned long fraction= 0;
  int digits= 0, fields;

  memset(ltime, 0, sizeof(*ltime));
  if (length >= sizeof(text))
    return 1;
  memcpy(text, str, length);
  text[length]= 0;
  fields= sscanf(text, "%u-%u-%u %u:%u:%u", &ltime->year, &ltime->month,
                 &ltime->day, &ltime->hour, &ltime->minute, &ltime->second);
  if (fields < 3)
    return 1;
  ltime->time_type= fields > 3 ? MYSQL_TIMESTAMP_DATETIME :
                                 MYSQL_TIMESTAMP_DATE;
  if ((dot= strchr(text, '.')))
    for (dot++; *dot >= '0' && *dot <= '9' && digits < 6; dot++, digits++)
      fraction= fraction * 10 + (unsigned long) (*dot - '0');
  for (; digits < 6; digits++)
    fraction*= 10;
  ltime->second_part= fraction;
  return 0;
}


/*
  A number's text ends at length, not at a NUL: the values of a prepared
  statement's row follow one another. Copied to end with a NUL for strtod()
  and atoi(); NULL when out of memory.
*/
static char *number_text(const char *str, size_t length, char *buffer,
                         size_t size)
{
  char *text= length < size ? buffer : (char *) malloc(length + 1);
  if (text)
  {
    memcpy(text, str, length);
    text[length]= 0;
  }
  return text;
}


static JSValue number_value(JSContext *ctx, const char *str, size_t length,
                            int is_year)
{
  char buffer[64], *text= number_text(str, length, buffer, sizeof(buffer));
  JSValue value;
  if (!text)
    return JS_ThrowOutOfMemory(ctx);
  value= is_year ? JS_NewInt32(ctx, atoi(text))
                 : JS_NewFloat64(ctx, strtod(text, NULL));
  if (text != buffer)
    free(text);
  return value;
}


JSValue js_from_sql(JSContext *ctx, int field_type, unsigned int flags,
                    const char *str, size_t length,
                    const struct charset_info_st *cs,
                    const struct js_options *options)
{
  switch (field_type) {
  case MYSQL_TYPE_TINY: case MYSQL_TYPE_SHORT: case MYSQL_TYPE_INT24:
  case MYSQL_TYPE_LONG: case MYSQL_TYPE_LONGLONG:
    {
      char text[24];
      if (length >= sizeof(text))
        length= sizeof(text) - 1;
      memcpy(text, str, length);
      text[length]= 0;
      return (flags & JS_TYPE_UNSIGNED) ?
        integer_value(ctx, (long long) strtoull(text, NULL, 10), 1, options) :
        integer_value(ctx, strtoll(text, NULL, 10), 0, options);
    }
  case MYSQL_TYPE_YEAR:
    return number_value(ctx, str, length, 1);
  case MYSQL_TYPE_FLOAT: case MYSQL_TYPE_DOUBLE:
    return number_value(ctx, str, length, 0);
  case MYSQL_TYPE_DECIMAL: case MYSQL_TYPE_NEWDECIMAL:
    if (options->decimal_type == JS_DEC_NUMBER)
      return number_value(ctx, str, length, 0);
    return JS_NewStringLen(ctx, str, length);
  case MYSQL_TYPE_DATE: case MYSQL_TYPE_NEWDATE: case MYSQL_TYPE_DATETIME:
  case MYSQL_TYPE_DATETIME2: case MYSQL_TYPE_TIMESTAMP:
  case MYSQL_TYPE_TIMESTAMP2:
    {
      MYSQL_TIME ltime;
      if (parse_time(str, length, &ltime))
        return JS_NULL;
      return js_from_time(ctx, js_current(ctx), &ltime);
    }
  case MYSQL_TYPE_TIME: case MYSQL_TYPE_TIME2:
    return JS_NewStringLen(ctx, str, length);
  case MYSQL_TYPE_BIT:
    {
      /* The bytes of the number, the highest first */
      unsigned long long nr= 0;
      size_t i;
      for (i= 0; i < length; i++)
        nr= nr << 8 | (unsigned char) str[i];
      return bit_value(ctx, nr);
    }
  default:
    break;
  }
  if (flags & (JS_TYPE_JSON | JS_TYPE_SET))
  {
    JSValue text= js_new_string(ctx, str, length, cs), value;
    if (JS_IsException(text))
      return text;
    value= helper(ctx, (flags & JS_TYPE_JSON) ? "parseJSON" : "newSet", text);
    JS_FreeValue(ctx, text);
    return value;
  }
  if (cs && cs->number == BINARY_CHARSET)
  {
    JSValue args[3], array;
    args[0]= JS_NewArrayBufferCopy(ctx, (const uint8_t *) str, length);
    if (JS_IsException(args[0]))
      return args[0];
    /* The offset and the length too: the constructor reads all three */
    args[1]= JS_NewInt32(ctx, 0);
    args[2]= JS_NewInt64(ctx, (int64_t) length);
    array= JS_NewTypedArray(ctx, 3, args, JS_TYPED_ARRAY_UINT8);
    JS_FreeValue(ctx, args[0]);
    return array;
  }
  return js_new_string(ctx, str, length, cs);
}


JSValue js_argument(JSContext *ctx, MYSQL_PSM_CONTEXT context, int idx,
                    const struct js_type *type,
                    const struct js_options *options)
{
  int null= context->cb->val_null(context, idx), field_type;

  if (null < 0)
    return JS_EXCEPTION;
  if (null)
    return JS_NULL;
  switch ((field_type= context->cb->param_type(context, idx))) {
  case MYSQL_TYPE_TINY: case MYSQL_TYPE_SHORT: case MYSQL_TYPE_INT24:
  case MYSQL_TYPE_LONG: case MYSQL_TYPE_LONGLONG:
    return integer_value(ctx, context->cb->val_integer(context, idx),
                         (type->flags & JS_TYPE_UNSIGNED) != 0, options);
  case MYSQL_TYPE_YEAR:
    return JS_NewInt64(ctx, context->cb->val_integer(context, idx));
  case MYSQL_TYPE_BIT:
    return bit_value(ctx, (unsigned long long)
                     context->cb->val_integer(context, idx));
  case MYSQL_TYPE_FLOAT: case MYSQL_TYPE_DOUBLE:
    return JS_NewFloat64(ctx, context->cb->val_double(context, idx));
  case -1:
    return JS_EXCEPTION;
  default:
    {
      const struct charset_info_st *cs;
      size_t length;
      const char *str= context->cb->val_string(context, idx, &length, &cs);
      if (!str)
        return JS_EXCEPTION;
      return js_from_sql(ctx, field_type, type->flags, str, length, cs,
                         options);
    }
  }
}


/*
  A text from a helper, stored as utf8. Undefined means the helper did not
  take the value: 1 then, with nothing done.
*/
static int store_helper_text(JSContext *ctx, MYSQL_PSM_CONTEXT context,
                             int idx, const char *name, JSValueConst value)
{
  JSValue text= helper(ctx, name, value);
  const char *str;
  size_t length;
  int error;

  if (JS_IsException(text))
    return -1;
  if (JS_IsUndefined(text))
    return 1;
  str= JS_ToCStringLen(ctx, &length, text);
  JS_FreeValue(ctx, text);
  if (!str)
    return -1;
  error= context->cb->store_string(context, idx, str, length, NULL);
  JS_FreeCString(ctx, str);
  return error ? -1 : 0;
}


/* A Date: 1 if the value is none, else as store_*() */
static int store_date(JSContext *ctx, MYSQL_PSM_CONTEXT context, int idx,
                      JSValueConst value)
{
  JSValue time= helper(ctx, "dateTime", value);
  MYSQL_TIME ltime;
  double ms, seconds;
  long long whole;
  unsigned long microseconds;

  if (JS_IsException(time))
    return -1;
  if (JS_IsUndefined(time))
    return 1;
  if (JS_ToFloat64(ctx, &ms, time))
  {
    JS_FreeValue(ctx, time);
    return -1;
  }
  JS_FreeValue(ctx, time);
  if (!isfinite(ms))
  {
    JS_ThrowRangeError(ctx, "an invalid Date can not be stored");
    return -1;
  }
  seconds= floor(ms / 1000);
  whole= (long long) seconds;
  microseconds= (unsigned long) llround((ms - seconds * 1000) * 1000);
  if (context->cb->seconds_to_time(context, whole, microseconds, &ltime) ||
      context->cb->store_time(context, idx, &ltime))
    return -1;
  return 0;
}


/* Bytes, an ArrayBuffer or a view of one: 1 if the value is none */
static int store_bytes(JSContext *ctx, MYSQL_PSM_CONTEXT context, int idx,
                       JSValueConst value)
{
  JSValue buffer= helper(ctx, "bytes", value);
  uint8_t *bytes;
  size_t size;
  int error;

  if (JS_IsException(buffer))
    return -1;
  if (JS_IsUndefined(buffer))
    return 1;
  if (!(bytes= JS_GetArrayBuffer(ctx, &size, buffer)))
  {
    JS_FreeValue(ctx, buffer);
    return -1;
  }
  error= context->cb->store_string(context, idx, (const char *) bytes, size,
                                   context->binary);
  JS_FreeValue(ctx, buffer);
  return error ? -1 : 0;
}


/* A primitive value as its text, utf8 */
static int store_text(JSContext *ctx, MYSQL_PSM_CONTEXT context, int idx,
                      JSValueConst value)
{
  size_t length;
  const char *str= JS_ToCStringLen(ctx, &length, value);
  int error;
  if (!str)
    return -1;
  error= context->cb->store_string(context, idx, str, length, NULL);
  JS_FreeCString(ctx, str);
  return error ? -1 : 0;
}


/* A Number, which must be finite, rounded for an integer type */
static int store_number(JSContext *ctx, MYSQL_PSM_CONTEXT context, int idx,
                        double nr, int category, const char *name)
{
  if (!isfinite(nr))
  {
    JS_ThrowRangeError(ctx, "%s can not be stored in %s",
                       isnan(nr) ? "NaN" : "Infinity", name);
    return -1;
  }
  if (category == JS_CAT_INTEGER)
  {
    nr= floor(nr + 0.5);
    if (nr >= -9223372036854775808.0 && nr < 9223372036854775808.0)
      return context->cb->store_integer(context, idx, (long long) nr, 0) ?
             -1 : 0;
    if (nr >= 0 && nr < 18446744073709551616.0)
      return context->cb->store_integer(context, idx, (long long)
                                        (unsigned long long) nr, 1) ? -1 : 0;
  }
  return context->cb->store_double(context, idx, nr, -1) ? -1 : 0;
}


/* A BigInt into BIT, which holds 0 to 2^64-1 */
static int store_bit(JSContext *ctx, MYSQL_PSM_CONTEXT context, int idx,
                     JSValueConst value)
{
  long long bits;
  int is_unsigned, res= js_bigint_bits(ctx, value, &bits, &is_unsigned);

  if (res < 0)
    return -1;
  if (res || (!is_unsigned && bits < 0))
  {
    JS_ThrowRangeError(ctx, "the BigInt is out of the range of BIT");
    return -1;
  }
  return context->cb->store_integer(context, idx, bits, 1) ? -1 : 0;
}


int js_to_param(JSContext *ctx, MYSQL_PSM_CONTEXT context, int idx,
                const struct js_type *type, JSValueConst value)
{
  int category= type->category, tag= JS_VALUE_GET_TAG(value), done;
  const char *name;

  if (category == JS_CAT_UNKNOWN && idx >= 0)
    category= category_of(context->cb->param_type(context, idx));
  name= category == JS_CAT_INTEGER ? "an integer type" :
        category == JS_CAT_REAL ? "a number type" :
        category == JS_CAT_DATE ? "a date type" :
        category == JS_CAT_TIME ? "TIME" : "a text type";

  if (JS_IsNull(value) || JS_IsUndefined(value))
    return context->cb->store_null(context, idx) ? -1 : 0;
  if (type->flags & JS_TYPE_JSON)
    return store_helper_text(ctx, context, idx, "jsonText", value);
  if (tag == JS_TAG_BOOL)
    return context->cb->store_integer(context, idx, JS_ToBool(ctx, value), 0) ?
           -1 : 0;
  if (tag == JS_TAG_INT)
    return context->cb->store_integer(context, idx, JS_VALUE_GET_INT(value),
                                      0) ? -1 : 0;
  if (JS_TAG_IS_FLOAT64(tag))
  {
    double nr= JS_VALUE_GET_FLOAT64(value);
    if (category == JS_CAT_UNKNOWN || category == JS_CAT_TEXT)
    {
      if (!isfinite(nr))
        return store_text(ctx, context, idx, value);
      category= JS_CAT_REAL;
    }
    return store_number(ctx, context, idx, nr, category, name);
  }
  /* BIT takes text as its bytes: a BigInt goes as a number */
  if ((tag == JS_TAG_BIG_INT || tag == JS_TAG_SHORT_BIG_INT) &&
      (type->flags & JS_TYPE_BIT))
    return store_bit(ctx, context, idx, value);
  /* A BigInt as its digits: the field checks the range */
  if (tag == JS_TAG_BIG_INT || tag == JS_TAG_SHORT_BIG_INT ||
      JS_IsString(value))
    return store_text(ctx, context, idx, value);
  if (!JS_IsObject(value))
  {
    /* A Symbol has no text of its own: the error of ToString */
    return store_text(ctx, context, idx, value);
  }

  if ((done= store_date(ctx, context, idx, value)) <= 0)
    return done;
  if (category == JS_CAT_INTEGER || category == JS_CAT_REAL ||
      category == JS_CAT_DATE || category == JS_CAT_TIME)
  {
    JS_ThrowTypeError(ctx, "an object can not be stored in %s", name);
    return -1;
  }
  if ((done= store_helper_text(ctx, context, idx, "setText", value)) <= 0)
    return done;
  if ((done= store_bytes(ctx, context, idx, value)) <= 0)
    return done;
  return store_helper_text(ctx, context, idx, "jsonText", value);
}
