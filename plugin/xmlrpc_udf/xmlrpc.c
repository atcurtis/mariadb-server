/*
Copyright (c) 2007-2012 Antony T Curtis
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are
met:

    * Redistributions of source code must retain the above copyright
notice, this list of conditions and the following disclaimer.

    * Neither the name of External Language Stored Procedures for
MySQL nor the names of its contributors may be used to endorse or
promote products derived from this software without specific prior
written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
"AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
*/

#include <my_global.h>
#include <m_ctype.h>
#include <mysql.h>
#include <mysqld_error.h>
#include <mysql/plugin_psm.h>

#include <curl/curl.h>
#include <libxml/parser.h>
#include <libxml/xmlreader.h>

/*
  The external name must be an xmlrpc or xmlrpcs URL scheme
  for example xmlrpc://time.userland.com/RPC2;currentTime.getCurrentTime
  A user and a password can be given: xmlrpcs://user:password@host/path;method

  What the server at the other end sends is not trusted. The size of a reply is
  checked while it arrives, and it is read as a stream of XML nodes, so there is
  never a document in memory. The depth of nested values is limited because they
  are read and freed by recursive functions.
*/

#define MAX_REPLY_LENGTH (4*1024*1024)
#define MAX_DEPTH 64
#define MAX_COLUMNS 4096

/* How often a call looks if it has been killed */
#define POLL_MILLISECONDS 100

/* The longest string which does not need a TEXT column */
#define MAX_VARCHAR_WIDTH 16383

#define BINARY_CHARSET_NUMBER 63


struct st_mysql_psmroutine
{
  char *url;                    /* for libcurl, without user and password */
  const char *user, *password;  /* NULL if there are none */
  const char *method_name;
  char *text;                   /* what the others point into */
};


static void report(const char *message)
{
  my_error(ER_ERROR_WHEN_EXECUTING_COMMAND, MYF(0), "XMLRPC", message);
}


/*
  What went wrong, or an empty string.
  Functions which can fail return non-zero, after they have set it.
*/

typedef struct st_fault
{
  char message[256];
} FAULT;

static int set_fault(FAULT *fault, const char *format, ...)
  ATTRIBUTE_FORMAT(printf, 2, 3);

static int set_fault(FAULT *fault, const char *format, ...)
{
  va_list args;
  if (!*fault->message)         /* the first one is the reason */
  {
    va_start(args, format);
    vsnprintf(fault->message, sizeof(fault->message), format, args);
    va_end(args);
  }
  return 1;
}

static int out_of_memory(FAULT *fault)
{
  return set_fault(fault, "out of memory");
}


/* A string which grows. It is always zero terminated, after the first append */

typedef struct st_buffer
{
  char *str;
  size_t length, allocated;
} BUFFER;

static int reserve(FAULT *fault, BUFFER *buffer, size_t length)
{
  size_t needed= buffer->length + length + 1;
  if (needed > buffer->allocated)
  {
    size_t size= needed + needed / 2 + 64;
    char *str= (char*) realloc(buffer->str, size);
    if (!str)
      return out_of_memory(fault);
    buffer->str= str;
    buffer->allocated= size;
  }
  return 0;
}

static int append(FAULT *fault, BUFFER *buffer, const char *str, size_t length)
{
  if (reserve(fault, buffer, length))
    return 1;
  memcpy(buffer->str + buffer->length, str, length);
  buffer->length+= length;
  buffer->str[buffer->length]= 0;
  return 0;
}

static int append_xml(FAULT *fault, BUFFER *buffer, const char *xml)
{
  return append(fault, buffer, xml, strlen(xml));
}


/*************************************************************************
  Plugin and routine
*/

/*
  Initialize the PSM plugin at server start or plugin installation.

  SYNOPSIS
    xmlrpc_plugin_init()

  DESCRIPTION
    Initializes libcurl and libxml2.

  RETURN VALUE
    0                    success
    1                    failure
*/

static int xmlrpc_plugin_init(void *arg __attribute__((unused)))
{
  if (curl_global_init(CURL_GLOBAL_DEFAULT))
    return 1;
  xmlInitParser();
  return 0;
}


/*
  Terminate the PSM plugin at server shutdown or plugin deinstallation.

  SYNOPSIS
    xmlrpc_plugin_deinit()

  DESCRIPTION
    Releases libcurl.

  RETURN VALUE
    0                    success
    1                    failure (cannot happen)
*/

static int xmlrpc_plugin_deinit(void *arg __attribute__((unused)))
{
  /* libxml2 has no counter, another plugin could still use it */
  curl_global_cleanup();
  return 0;
}


static int hex_digit(char c)
{
  if (c >= '0' && c <= '9')
    return c - '0';
  c|= 0x20;
  return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}


/*
  Decode %XX in place. As in libcurl, a '%' without two hexadecimal digits
  stands for itself. Returns non-zero for a zero byte.
*/

static int decode_percent(char *str)
{
  char *to= str;
  int high, low;

  while (*str)
  {
    if (*str == '%' && (high= hex_digit(str[1])) >= 0 &&
        (low= hex_digit(str[2])) >= 0)
    {
      if (!(high | low))
        return 1;
      *to++= (char) (high << 4 | low);
      str+= 3;
    }
    else
      *to++= *str++;
  }
  *to= 0;
  return 0;
}


/* Split the URL in place. Returns non-zero if it is malformed. */

static int parse_xmlrpc_url(MYSQL_PSM_ROUTINE routine)
{
  char *url= routine->text, *host, *path, *method, *login= NULL, *password;
  int secure= 0;

  if (strncasecmp(url, "xmlrpc", 6))
    return 1;
  host= url + 6;
  if (*host == 's' || *host == 'S')
  {
    secure= 1;
    host++;
  }
  if (strncmp(host, "://", 3))
    return 1;
  host+= 3;

  /* Without a path the method comes directly after the host */
  path= host + strcspn(host, "/;");
  if (!(method= strchr(path, ';')))
    return 1;
  *method++= 0;
  /* What comes after a question mark was meant for types of arguments */
  if (!*method || strchr(method, '?'))
    return 1;

  /* The password can have a '@' in it, the host can not */
  for (password= path; password > host; password--)
  {
    if (password[-1] == '@')
    {
      login= host;
      host= password;
      host[-1]= 0;
      break;
    }
  }
  if (host == path)
    return 1;

  /* The URL for libcurl is shorter than the original one */
  strcpy(routine->url, secure ? "https://" : "http://");
  strcat(routine->url, host);
  routine->method_name= method;
  if (login)
  {
    if ((password= strchr(login, ':')))
      *password++= 0;
    routine->user= login;
    routine->password= password ? password : "";
    if (decode_percent(login) || (password && decode_percent(password)))
      return 1;
  }
  return 0;
}


static int xmlrpc_plugin_release(MYSQL_THD thd __attribute__((unused)),
                                 MYSQL_PSM_ROUTINE handle)
{
  free(handle->text);
  free(handle->url);
  free(handle);
  return 0;
}


static int xmlrpc_plugin_find(MYSQL_THD thd, MYSQL_PSM_ROUTINE *handle,
                              const char *name, size_t name_length,
                              const struct st_mysql_psm_param *params __attribute__((unused)),
                              int param_count __attribute__((unused)),
                              const struct st_mysql_psm_using *libs __attribute__((unused)),
                              int lib_count __attribute__((unused)))
{
  MYSQL_PSM_ROUTINE routine=
    (MYSQL_PSM_ROUTINE) calloc(1, sizeof(struct st_mysql_psmroutine));

  if (!routine ||
      !(routine->text= (char*) malloc(name_length + 1)) ||
      !(routine->url= (char*) malloc(name_length + 1)))
    report("out of memory");
  else
  {
    memcpy(routine->text, name, name_length);
    routine->text[name_length]= 0;
    if (strlen(routine->text) == name_length && !parse_xmlrpc_url(routine))
    {
      *handle= routine;
      return 0;
    }
    report("malformed url");
  }
  if (routine)
    xmlrpc_plugin_release(thd, routine);
  return -1;
}


/*************************************************************************
  From SQL to XML-RPC
*/

/* Append a character below 0x80 */

static int append_ascii(FAULT *fault, BUFFER *buffer, char c)
{
  switch (c) {
  case '<':
    return append_xml(fault, buffer, "&lt;");
  case '>':
    return append_xml(fault, buffer, "&gt;");
  case '&':
    return append_xml(fault, buffer, "&amp;");
  case '\r':
    /* Else the XML parser of the server takes it for part of a line end */
    return append_xml(fault, buffer, "&#xD;");
  default:
    if ((uchar) c < 0x20 && c != '\n' && c != '\t')
      return set_fault(fault, "XML does not allow the character 0x%02X, "
                       "send it as BLOB", (uchar) c);
    return append(fault, buffer, &c, 1);
  }
}


/*
  The functions of the server to convert a string are not available to a
  plugin, but those of the character set are. What can not be converted becomes
  a '?'.
*/

static int append_string(FAULT *fault, BUFFER *buffer, const char *str,
                         size_t length, CHARSET_INFO *cs)
{
  const uchar *pos= (const uchar*) str, *end= pos + length;

  while (pos < end)
  {
    my_wc_t wc;
    char utf8[4];
    int res= my_ci_mb_wc(cs, &wc, pos, end);
    if (res > 0)
      pos+= res;
    else
    {
      wc= '?';
      pos+= res < 0 && res > MY_CS_TOOSMALL ? -res : (int) cs->mbminlen;
    }
    if (wc < 0x80)
      res= append_ascii(fault, buffer, (char) wc);
    else if (wc < 0x800)
    {
      utf8[0]= (char) (0xC0 | (wc >> 6));
      utf8[1]= (char) (0x80 | (wc & 0x3F));
      res= append(fault, buffer, utf8, 2);
    }
    else if (wc < 0x10000)
    {
      if (wc == 0xFFFE || wc == 0xFFFF || (wc >= 0xD800 && wc <= 0xDFFF))
        return set_fault(fault, "XML does not allow the character 0x%04X, "
                         "send it as BLOB", (uint) wc);
      utf8[0]= (char) (0xE0 | (wc >> 12));
      utf8[1]= (char) (0x80 | ((wc >> 6) & 0x3F));
      utf8[2]= (char) (0x80 | (wc & 0x3F));
      res= append(fault, buffer, utf8, 3);
    }
    else
    {
      utf8[0]= (char) (0xF0 | (wc >> 18));
      utf8[1]= (char) (0x80 | ((wc >> 12) & 0x3F));
      utf8[2]= (char) (0x80 | ((wc >> 6) & 0x3F));
      utf8[3]= (char) (0x80 | (wc & 0x3F));
      res= append(fault, buffer, utf8, 4);
    }
    if (res)
      return 1;
  }
  return 0;
}


/*
  XML-RPC allows no exponent. Use as many digits as needed to get the same
  number back, but not more.
*/

static int append_double(FAULT *fault, BUFFER *buffer, double nr)
{
  char str[1500];
  int digits, decimals;

  for (digits= 1; digits < 17; digits++)
  {
    snprintf(str, sizeof(str), "%.*e", digits - 1, nr);
    if (strtod(str, NULL) == nr)
      break;
  }
  snprintf(str, sizeof(str), "%.*e", digits - 1, nr);
  decimals= digits - 1 - atoi(strchr(str, 'e') + 1);
  snprintf(str, sizeof(str), "%.*f", MY_MAX(decimals, 1), nr);
  return append_xml(fault, buffer, str);
}


static int append_base64(FAULT *fault, BUFFER *buffer, const char *str,
                         size_t length)
{
  if (length > (size_t) my_base64_encode_max_arg_length())
    return set_fault(fault, "the value is too long");
  if (!length)
    return 0;
  if (reserve(fault, buffer, my_base64_needed_encoded_length((int) length)))
    return 1;
  my_base64_encode(str, length, buffer->str + buffer->length);
  buffer->length+= strlen(buffer->str + buffer->length);
  return 0;
}


/* Append a parameter. Returns non-zero also for an error in a callback. */

static int append_parameter(FAULT *fault, BUFFER *buffer,
                            MYSQL_PSM_CONTEXT context, int i)
{
  const struct st_mysql_psmcallbacks *cb= context->cb;
  CHARSET_INFO *cs;
  const char *str;
  char number[64];
  size_t length;
  int type= cb->param_type(context, i), is_null= cb->val_null(context, i);

  if (type < 0 || is_null < 0)
    return 1;
  if (is_null)
    return append_xml(fault, buffer, "<nil/>");

  switch (type) {
  case MYSQL_TYPE_FLOAT:
  case MYSQL_TYPE_DOUBLE:
    return append_xml(fault, buffer, "<double>") ||
           append_double(fault, buffer, cb->val_double(context, i)) ||
           append_xml(fault, buffer, "</double>");
  case MYSQL_TYPE_TINY:
  case MYSQL_TYPE_SHORT:
  case MYSQL_TYPE_INT24:
  case MYSQL_TYPE_LONG:
  case MYSQL_TYPE_YEAR:
  case MYSQL_TYPE_LONGLONG:
  {
    long long nr= cb->val_integer(context, i);
    /* Not all servers know i8, so use it only for BIGINT or if it is needed */
    const char *tag= type != MYSQL_TYPE_LONGLONG && nr == (int32) nr ?
                     "int" : "i8";
    if (type == MYSQL_TYPE_LONGLONG && nr < 0)
    {
      /* A large unsigned value looks negative */
      if (!(str= cb->val_string(context, i, &length, &cs)))
        return 1;
      if (*str != '-')
        return set_fault(fault, "the integer is too large");
    }
    snprintf(number, sizeof(number), "<%s>%lld</%s>", tag, nr, tag);
    return append_xml(fault, buffer, number);
  }
  default:
    break;
  }

  if (!(str= cb->val_string(context, i, &length, &cs)))
    return 1;

  switch (type) {
  case MYSQL_TYPE_DATE:
  case MYSQL_TYPE_NEWDATE:
  case MYSQL_TYPE_DATETIME:
  case MYSQL_TYPE_TIMESTAMP:
  {
    /* XML-RPC knows no fractions */
    uint year, month, day, hour= 0, minute= 0, second= 0;
    if (sscanf(str, "%4u-%2u-%2u %2u:%2u:%2u",
               &year, &month, &day, &hour, &minute, &second) < 3 ||
        !month || !day)
      return set_fault(fault, "not a full date");
    snprintf(number, sizeof(number), "%04u%02u%02uT%02u:%02u:%02u",
             year, month, day, hour, minute, second);
    return append_xml(fault, buffer, "<dateTime.iso8601>") ||
           append_xml(fault, buffer, number) ||
           append_xml(fault, buffer, "</dateTime.iso8601>");
  }
  default:
    if (cs->number == BINARY_CHARSET_NUMBER)
      return append_xml(fault, buffer, "<base64>") ||
             append_base64(fault, buffer, str, length) ||
             append_xml(fault, buffer, "</base64>");
    /* Also DECIMAL, which would not fit into a double, and TIME */
    return append_xml(fault, buffer, "<string>") ||
           append_string(fault, buffer, str, length, cs) ||
           append_xml(fault, buffer, "</string>");
  }
}


static int build_request(FAULT *fault, BUFFER *buffer,
                         MYSQL_PSM_CONTEXT context, const char *method_name)
{
  unsigned int i;

  if (append_xml(fault, buffer, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                                "<methodCall><methodName>"))
    return 1;
  /* The name is in utf8 already */
  for (; *method_name; method_name++)
  {
    if ((uchar) *method_name < 0x80 ?
        append_ascii(fault, buffer, *method_name) :
        append(fault, buffer, method_name, 1))
      return 1;
  }
  if (append_xml(fault, buffer, "</methodName>\n<params>\n"))
    return 1;
  for (i= 0; i < context->arg_count; i++)
  {
    if (append_xml(fault, buffer, "<param><value>") ||
        append_parameter(fault, buffer, context, i) ||
        append_xml(fault, buffer, "</value></param>\n"))
      return 1;
  }
  return append_xml(fault, buffer, "</params></methodCall>\n");
}


/*************************************************************************
  Reading the reply
*/

typedef struct st_value
{
  enum enum_value_type
  {
    VALUE_NIL, VALUE_INTEGER, VALUE_DOUBLE, VALUE_DATETIME, VALUE_STRING,
    VALUE_BINARY, VALUE_ARRAY, VALUE_STRUCT
  } type;
  unsigned int count;           /* of an array or a struct */
  union
  {
    long long integer;
    double real;
    struct
    {
      unsigned int microsecond;
      unsigned short year;
      uchar month, day, hour, minute, second;
    } datetime;
    struct
    {
      char *str;
      size_t length;
    } string;                   /* also binary */
    struct
    {
      struct st_value *values;
      char **names;             /* NULL for an array */
    } items;
  } u;
} VALUE;


static void free_value(VALUE *value)
{
  unsigned int i;
  switch (value->type) {
  case VALUE_STRING:
  case VALUE_BINARY:
    free(value->u.string.str);
    break;
  case VALUE_ARRAY:
  case VALUE_STRUCT:
    for (i= 0; i < value->count; i++)
    {
      free_value(&value->u.items.values[i]);
      if (value->type == VALUE_STRUCT)
        free(value->u.items.names[i]);
    }
    free(value->u.items.values);
    free(value->u.items.names);
    break;
  default:
    break;
  }
  memset(value, 0, sizeof(*value));
}


typedef struct st_reader
{
  xmlTextReaderPtr xml;
  FAULT *fault;
} READER;


static void handle_xml_error(void *arg, const char *message,
                             xmlParserSeverities severity,
                             xmlTextReaderLocatorPtr locator
                             __attribute__((unused)))
{
  if (severity == XML_PARSER_SEVERITY_ERROR)
    set_fault((FAULT*) arg, "not valid XML: %.*s",
              (int) strcspn(message, "\n"), message);
}


enum enum_node { NODE_ERROR, NODE_EOF, NODE_START, NODE_END, NODE_TEXT };

/* Go to the next node which has a meaning */

static enum enum_node next_node(READER *reader)
{
  for (;;)
  {
    int res= xmlTextReaderRead(reader->xml);
    if (res < 0 || *reader->fault->message)
    {
      set_fault(reader->fault, "not valid XML");
      return NODE_ERROR;
    }
    if (!res)
      return NODE_EOF;

    switch (xmlTextReaderNodeType(reader->xml)) {
    case XML_READER_TYPE_ELEMENT:
      return NODE_START;
    case XML_READER_TYPE_END_ELEMENT:
      return NODE_END;
    case XML_READER_TYPE_TEXT:
    case XML_READER_TYPE_CDATA:
    case XML_READER_TYPE_WHITESPACE:
    case XML_READER_TYPE_SIGNIFICANT_WHITESPACE:
      return NODE_TEXT;
    case XML_READER_TYPE_COMMENT:
    case XML_READER_TYPE_PROCESSING_INSTRUCTION:
    case XML_READER_TYPE_XML_DECLARATION:
      break;
    default:
      /* Nobody needs a DTD or entities here, only an attacker */
      set_fault(reader->fault, "the reply has a DTD or an entity");
      return NODE_ERROR;
    }
  }
}


/* The name of the current element, without the prefix of a namespace */

static const char *element_name(READER *reader)
{
  const char *name= (const char*) xmlTextReaderConstName(reader->xml);
  const char *colon= name ? strchr(name, ':') : NULL;
  return colon ? colon + 1 : name ? name : "";
}


static int is_element(READER *reader, const char *name)
{
  return !strcmp(element_name(reader), name);
}


static int unexpected(READER *reader)
{
  if (xmlTextReaderNodeType(reader->xml) == XML_READER_TYPE_ELEMENT)
    return set_fault(reader->fault, "unexpected element %.60s in the reply",
                     element_name(reader));
  return set_fault(reader->fault, "the reply is not an XML-RPC response");
}


/* Like next_node(), where only elements and white space are allowed */

static enum enum_node next_element(READER *reader)
{
  enum enum_node node;
  while ((node= next_node(reader)) == NODE_TEXT)
  {
    const char *text= (const char*) xmlTextReaderConstValue(reader->xml);
    if (text && text[strspn(text, " \t\r\n")])
    {
      set_fault(reader->fault, "unexpected text in the reply");
      return NODE_ERROR;
    }
  }
  return node;
}


/* Go to the next element, which must have this name */

static int enter_element(READER *reader, const char *name)
{
  enum enum_node node= next_element(reader);
  if (node == NODE_ERROR)
    return 1;
  return node != NODE_START || !is_element(reader, name) ||
         xmlTextReaderIsEmptyElement(reader->xml) ? unexpected(reader) : 0;
}


static int leave_element(READER *reader)
{
  enum enum_node node= next_element(reader);
  return node == NODE_ERROR || (node != NODE_END && unexpected(reader));
}


static int append_node_text(READER *reader, BUFFER *text)
{
  const char *str= (const char*) xmlTextReaderConstValue(reader->xml);
  return str && append_xml(reader->fault, text, str);
}


/* Read the text up to the end of the current element, which has no others */

static int read_text(READER *reader, BUFFER *text)
{
  enum enum_node node= NODE_END;

  if (append(reader->fault, text, "", 0))
    return 1;
  if (!xmlTextReaderIsEmptyElement(reader->xml))
  {
    while ((node= next_node(reader)) == NODE_TEXT)
    {
      if (append_node_text(reader, text))
        return 1;
    }
  }
  return node == NODE_ERROR || (node != NODE_END && unexpected(reader));
}


/* Set a value from the text between the tags of its type */

static int convert_text(FAULT *fault, const char *type, BUFFER *text,
                        VALUE *value)
{
  char *str= text->str, *end= str + text->length;

  if (!strcmp(type, "string"))
  {
    value->type= VALUE_STRING;
    value->u.string.str= text->str;
    value->u.string.length= text->length;
    memset(text, 0, sizeof(*text));
    return 0;
  }
  if (!strcmp(type, "base64"))
  {
    /* The result is shorter, so it can be decoded in place */
    const char *decoded_end= end;
    int length= text->length ?
                my_base64_decode(str, text->length, str, &decoded_end, 0) : 0;
    if (length < 0 ||
        decoded_end + strspn(decoded_end, " \t\r\n") != end)
      return set_fault(fault, "bad base64 value in the reply");
    value->type= VALUE_BINARY;
    value->u.string.str= str;
    value->u.string.length= length;
    memset(text, 0, sizeof(*text));
    return 0;
  }

  while (str < end && strchr(" \t\r\n", *str))
    str++;
  while (str < end && strchr(" \t\r\n", end[-1]))
    end--;
  *end= 0;

  if (!strcmp(type, "int") || !strcmp(type, "i8") || !strcmp(type, "i4") ||
      !strcmp(type, "i2") || !strcmp(type, "i1"))
  {
    char *number_end;
    errno= 0;
    value->type= VALUE_INTEGER;
    value->u.integer= strtoll(str, &number_end, 10);
    if (str == end || number_end != end || errno)
      return set_fault(fault, "bad integer '%.40s' in the reply", str);
    return 0;
  }
  if (!strcmp(type, "boolean"))
  {
    value->type= VALUE_INTEGER;
    value->u.integer= *str == '1';
    if (strcmp(str, "0") && strcmp(str, "1"))
      return set_fault(fault, "bad boolean '%.40s' in the reply", str);
    return 0;
  }
  if (!strcmp(type, "double"))
  {
    char *number_end;
    value->type= VALUE_DOUBLE;
    value->u.real= strtod(str, &number_end);
    /* strtod() knows more than SQL does */
    if (str == end || number_end != end || !isfinite(value->u.real) ||
        str[strspn(str, "+-.0123456789eE")])
      return set_fault(fault, "bad double '%.40s' in the reply", str);
    return 0;
  }
  if (!strcmp(type, "dateTime.iso8601"))
  {
    /* Some servers use the long form of the date, or have fractions */
    uint year, month, day, hour, minute, second, microsecond= 0, unit= 100000;
    int used= 0;
    if ((sscanf(str, "%4u%2u%2uT%2u:%2u:%2u%n", &year, &month, &day,
                &hour, &minute, &second, &used) < 6 &&
         sscanf(str, "%4u-%2u-%2uT%2u:%2u:%2u%n", &year, &month, &day,
                &hour, &minute, &second, &used) < 6) ||
        strspn(str, "0123456789-T:.Z") != (size_t) (end - str) ||
        month < 1 || month > 12 || day < 1 || day > 31 ||
        hour > 23 || minute > 59 || second > 59)
      return set_fault(fault, "bad dateTime '%.40s' in the reply", str);
    if (str[used] == '.')
    {
      for (used++; str[used] >= '0' && str[used] <= '9'; used++, unit/= 10)
        microsecond+= (str[used] - '0') * unit;
    }
    if (str[used] == 'Z')
      used++;
    if (str + used != end)
      return set_fault(fault, "bad dateTime '%.40s' in the reply", str);
    value->type= VALUE_DATETIME;
    value->u.datetime.year= (unsigned short) year;
    value->u.datetime.month= (uchar) month;
    value->u.datetime.day= (uchar) day;
    value->u.datetime.hour= (uchar) hour;
    value->u.datetime.minute= (uchar) minute;
    value->u.datetime.second= (uchar) second;
    value->u.datetime.microsecond= microsecond;
    return 0;
  }
  return set_fault(fault, "unknown type %.60s in the reply", type);
}


/* Make room for one more item. What is new is nil, so it can be freed. */

static VALUE *add_item(FAULT *fault, VALUE *value)
{
  /* Grow when the number is a power of two */
  if (!(value->count & (value->count - 1)))
  {
    size_t size= value->count ? value->count * 2 : 1;
    VALUE *values= (VALUE*) realloc(value->u.items.values,
                                    size * sizeof(VALUE));
    if (values)
      value->u.items.values= values;
    if (values && value->type == VALUE_STRUCT)
    {
      char **names= (char**) realloc(value->u.items.names,
                                     size * sizeof(char*));
      if (names)
        value->u.items.names= names;
      else
        values= NULL;
    }
    if (!values)
    {
      out_of_memory(fault);
      return NULL;
    }
  }
  if (value->type == VALUE_STRUCT)
    value->u.items.names[value->count]= NULL;
  memset(&value->u.items.values[value->count], 0, sizeof(VALUE));
  return &value->u.items.values[value->count++];
}


static int read_value(READER *reader, VALUE *value, int depth);


/* Read up to the end of <array> */

static int read_array(READER *reader, VALUE *value, int depth)
{
  enum enum_node node;
  int empty;

  value->type= VALUE_ARRAY;
  if (xmlTextReaderIsEmptyElement(reader->xml))
    return unexpected(reader);
  if ((node= next_element(reader)) == NODE_ERROR)
    return 1;
  if (node != NODE_START || !is_element(reader, "data"))
    return unexpected(reader);
  empty= xmlTextReaderIsEmptyElement(reader->xml);
  while (!empty && (node= next_element(reader)) != NODE_END)
  {
    VALUE *item;
    if (node == NODE_ERROR)
      return 1;
    if (node != NODE_START || !is_element(reader, "value"))
      return unexpected(reader);
    if (!(item= add_item(reader->fault, value)) ||
        read_value(reader, item, depth + 1))
      return 1;
  }
  return leave_element(reader);
}


/* Read up to the end of <struct> */

static int read_struct(READER *reader, VALUE *value, int depth)
{
  enum enum_node node;

  value->type= VALUE_STRUCT;
  if (xmlTextReaderIsEmptyElement(reader->xml))
    return 0;
  while ((node= next_element(reader)) != NODE_END)
  {
    BUFFER name= { NULL, 0, 0 };
    VALUE *item;
    if (node == NODE_ERROR)
      return 1;
    if (node != NODE_START || !is_element(reader, "member") ||
        xmlTextReaderIsEmptyElement(reader->xml))
      return unexpected(reader);
    if (!(item= add_item(reader->fault, value)) ||
        enter_element(reader, "name"))
      return 1;
    if (read_text(reader, &name))
    {
      free(name.str);
      return 1;
    }
    value->u.items.names[value->count - 1]= name.str;
    if ((node= next_element(reader)) == NODE_ERROR)
      return 1;
    if (node != NODE_START || !is_element(reader, "value"))
      return unexpected(reader);
    if (read_value(reader, item, depth + 1) || leave_element(reader))
      return 1;
  }
  return 0;
}


/* Read up to the end of the current element, which is a <value> */

static int read_value(READER *reader, VALUE *value, int depth)
{
  BUFFER text= { NULL, 0, 0 };
  enum enum_node node= NODE_END;
  int res= 1;

  if (depth > MAX_DEPTH)
    return set_fault(reader->fault, "the values in the reply are nested too "
                     "deep");
  if (append(reader->fault, &text, "", 0))
    return 1;
  if (!xmlTextReaderIsEmptyElement(reader->xml))
  {
    while ((node= next_node(reader)) == NODE_TEXT)
    {
      if (append_node_text(reader, &text))
        goto end;
    }
  }
  if (node == NODE_END)
    /* No type means string */
    res= convert_text(reader->fault, "string", &text, value);
  else if (node == NODE_START)
  {
    if (text.str[strspn(text.str, " \t\r\n")])
      set_fault(reader->fault, "unexpected text in the reply");
    else if (is_element(reader, "array"))
      res= read_array(reader, value, depth) || leave_element(reader);
    else if (is_element(reader, "struct"))
      res= read_struct(reader, value, depth) || leave_element(reader);
    else
    {
      char type[64];
      text.length= 0;
      snprintf(type, sizeof(type), "%s", element_name(reader));
      res= read_text(reader, &text) ||
           (strcmp(type, "nil") &&
            convert_text(reader->fault, type, &text, value)) ||
           leave_element(reader);
    }
  }
  else if (node == NODE_EOF)
    unexpected(reader);
end:
  free(text.str);
  return res;
}


/* Find a member, which is probably at the same place as in other structs */

static const VALUE *find_member(const VALUE *value, const char *name,
                                unsigned int place)
{
  unsigned int i;
  if (place < value->count && !strcmp(value->u.items.names[place], name))
    return &value->u.items.values[place];
  for (i= 0; i < value->count; i++)
  {
    if (!strcmp(value->u.items.names[i], name))
      return &value->u.items.values[i];
  }
  return NULL;
}


static int read_response(READER *reader, VALUE *value)
{
  enum enum_node node;

  if (enter_element(reader, "methodResponse"))
    return 1;
  if ((node= next_element(reader)) == NODE_ERROR)
    return 1;
  if (node != NODE_START || xmlTextReaderIsEmptyElement(reader->xml))
    return unexpected(reader);

  if (is_element(reader, "fault"))
  {
    const VALUE *message= NULL;
    if (enter_element(reader, "value") || read_value(reader, value, 1))
      return 1;
    if (value->type == VALUE_STRUCT)
      message= find_member(value, "faultString", 1);
    return set_fault(reader->fault, "RPC failed at server.  %s",
                     message && message->type == VALUE_STRING ?
                     message->u.string.str : "");
  }
  if (!is_element(reader, "params"))
    return unexpected(reader);
  if (enter_element(reader, "param"))
    return 1;
  if ((node= next_element(reader)) == NODE_ERROR)
    return 1;
  if (node != NODE_START || !is_element(reader, "value"))
    return unexpected(reader);
  if (read_value(reader, value, 1) ||
      leave_element(reader) || leave_element(reader) || leave_element(reader))
    return 1;
  /* Read the rest, there can be an error in it */
  node= next_element(reader);
  return node == NODE_ERROR || (node != NODE_EOF && unexpected(reader));
}


static int parse_reply(FAULT *fault, const BUFFER *reply, VALUE *value)
{
  READER reader;
  int res;

  if (!reply->length)
    return set_fault(fault, "the reply is empty");
  reader.fault= fault;
  if (!(reader.xml= xmlReaderForMemory(reply->str, (int) reply->length, NULL,
                                       NULL, XML_PARSE_NONET)))
    return out_of_memory(fault);
  xmlTextReaderSetErrorHandler(reader.xml, handle_xml_error, fault);
  res= read_response(&reader, value);
  xmlFreeTextReader(reader.xml);
  return res;
}


/*************************************************************************
  From XML-RPC to SQL

  These functions return non-zero if either there is a fault, or a callback has
  failed and the session has its error.
*/

static int store_value(MYSQL_PSM_CONTEXT context, const VALUE *value)
{
  const struct st_mysql_psmcallbacks *cb= context->cb;

  switch (value->type) {
  case VALUE_INTEGER:
    return cb->store_integer(context, -1, value->u.integer, 0);
  case VALUE_DOUBLE:
    return cb->store_double(context, -1, value->u.real, -1);
  case VALUE_STRING:
  case VALUE_BINARY:
    return cb->store_string(context, -1, value->u.string.str,
                            value->u.string.length, NULL);
  case VALUE_DATETIME:
  {
    MYSQL_TIME ltime;
    memset(&ltime, 0, sizeof(ltime));
    ltime.time_type= MYSQL_TIMESTAMP_DATETIME;
    ltime.year= value->u.datetime.year;
    ltime.month= value->u.datetime.month;
    ltime.day= value->u.datetime.day;
    ltime.hour= value->u.datetime.hour;
    ltime.minute= value->u.datetime.minute;
    ltime.second= value->u.datetime.second;
    ltime.second_part= value->u.datetime.microsecond;
    return cb->store_time(context, -1, &ltime);
  }
  default:
    /* Nil, and what does not fit into a column: an array or a struct */
    return cb->store_null(context, -1);
  }
}


/* A result set, in one of the forms which a server can send it */

typedef struct st_table
{
  enum
  {
    ARRAY_OF_VALUES,            /* one column */
    ARRAY_OF_STRUCTS,           /* one row each, columns can be missing */
    STRUCT_OF_VALUES,           /* one row */
    STRUCT_OF_ARRAYS            /* one column each, can differ in length */
  } form;
  const VALUE *value;
  unsigned int rows, columns;
  const char **names;           /* of the columns, NULL if it has none */
} TABLE_VALUE;


/* Returns NULL if there is no such cell */

static const VALUE *get_cell(const TABLE_VALUE *table, unsigned int row,
                             unsigned int column)
{
  const VALUE *values= table->value->u.items.values;

  switch (table->form) {
  case ARRAY_OF_VALUES:
    return &values[row];
  case ARRAY_OF_STRUCTS:
    return find_member(&values[row], table->names[column], column);
  case STRUCT_OF_VALUES:
    return &values[column];
  case STRUCT_OF_ARRAYS:
    return row < values[column].count ?
           &values[column].u.items.values[row] : NULL;
  }
  return NULL;
}


/* Find a type for all values of a column, and announce it */

static int send_column(MYSQL_PSM_CONTEXT context, const TABLE_VALUE *table,
                       unsigned int column)
{
  unsigned int row, types= 0, precision= 0;
  size_t width= 32;             /* enough for all which is not a string */
  int type;

  for (row= 0; row < table->rows; row++)
  {
    const VALUE *cell= get_cell(table, row, column);
    if (!cell || cell->type == VALUE_NIL || cell->type == VALUE_ARRAY ||
        cell->type == VALUE_STRUCT)
      continue;
    types|= 1U << cell->type;
    if (cell->type == VALUE_STRING)
      set_if_bigger(width, cell->u.string.length);
    if (cell->type == VALUE_DATETIME && cell->u.datetime.microsecond)
      precision= 6;
  }

  if (types & (1U << VALUE_BINARY))
    type= MYSQL_TYPE_LONG_BLOB;
  else if (types == 1U << VALUE_INTEGER)
    type= MYSQL_TYPE_LONGLONG;
  else if (types &&
           !(types & ~((1U << VALUE_INTEGER) | (1U << VALUE_DOUBLE))))
    type= MYSQL_TYPE_DOUBLE;
  else if (types == 1U << VALUE_DATETIME)
    type= MYSQL_TYPE_DATETIME;
  else
    type= MYSQL_TYPE_STRING;

  return context->cb->row_field(context,
                                table->names ? table->names[column] : "ARRAY",
                                type, width > MAX_VARCHAR_WIDTH ?
                                      0 /* TEXT */ : (unsigned int) width,
                                precision);
}


static int send_table(MYSQL_PSM_CONTEXT context, const TABLE_VALUE *table)
{
  const struct st_mysql_psmcallbacks *cb= context->cb;
  unsigned int row, column;

  for (column= 0; column < table->columns; column++)
  {
    if (send_column(context, table, column))
      return 1;
  }
  for (row= 0; row < table->rows; row++)
  {
    if (thd_kill_level(context->thd) != THD_IS_NOT_KILLED ||
        cb->row_prepare(context))
      return 1;
    for (column= 0; column < table->columns; column++)
    {
      const VALUE *cell= get_cell(table, row, column);
      if (cell ? store_value(context, cell) : cb->store_null(context, -1))
        return 1;
    }
    if (cb->row_send(context))
      return 1;
  }
  return cb->row_send_eof(context);
}


/* Each member which is new becomes a column */

static int add_columns(FAULT *fault, TABLE_VALUE *table, const VALUE *value)
{
  unsigned int i, j;

  for (i= 0; i < value->count; i++)
  {
    const char *name= value->u.items.names[i];
    if (i < table->columns && !strcmp(table->names[i], name))
      continue;
    for (j= 0; j < table->columns && strcmp(table->names[j], name); j++)
    {}
    if (j < table->columns)
      continue;
    if (table->columns == MAX_COLUMNS)
      return set_fault(fault, "the reply has too many columns");
    table->names[table->columns++]= name;
  }
  return 0;
}


/* Find the form of a result set which has names for its columns */

static int prepare_table(FAULT *fault, TABLE_VALUE *table, const VALUE *result)
{
  const VALUE *values= result->u.items.values;
  unsigned int i;

  if (result->type == VALUE_ARRAY)
  {
    table->form= ARRAY_OF_STRUCTS;
    table->rows= result->count;
    for (i= 0; i < result->count; i++)
    {
      if (values[i].type != VALUE_STRUCT)
        return set_fault(fault, "row %u of the reply is not a struct", i + 1);
      if (add_columns(fault, table, &values[i]))
        return 1;
    }
    return 0;
  }

  if (add_columns(fault, table, result))
    return 1;
  if (table->columns != result->count)
    return set_fault(fault, "two members of the reply have the same name");
  table->form= STRUCT_OF_ARRAYS;
  for (i= 0; i < result->count; i++)
  {
    if (values[i].type != VALUE_ARRAY)
    {
      table->form= STRUCT_OF_VALUES;
      table->rows= 1;
      return 0;
    }
    set_if_bigger(table->rows, values[i].count);
  }
  return 0;
}


static int store_result(FAULT *fault, MYSQL_PSM_CONTEXT context,
                        const VALUE *result)
{
  TABLE_VALUE table;
  int res;

  /* Each method returns something, a procedure has no use for a single value */
  if (result->type != VALUE_ARRAY && result->type != VALUE_STRUCT)
    return context->is_function ? store_value(context, result) : 0;

  memset(&table, 0, sizeof(table));
  table.value= result;
  if (result->type == VALUE_ARRAY &&
      (!result->count || result->u.items.values[0].type != VALUE_STRUCT))
  {
    table.form= ARRAY_OF_VALUES;
    table.rows= result->count;
    table.columns= 1;
    return send_table(context, &table);
  }

  if (!(table.names= (const char**) malloc(MAX_COLUMNS * sizeof(char*))))
    return out_of_memory(fault);
  if (!(res= prepare_table(fault, &table, result)))
  {
    if (table.columns)
      res= send_table(context, &table);
    else if (context->is_function)
      res= set_fault(fault, "the result is empty");
    /* No column, no result set */
  }
  free(table.names);
  return res;
}


/*************************************************************************
  The call
*/

struct st_reply
{
  BUFFER body;
  FAULT *fault;
};


/* Anything but the given length stops the transfer */

static size_t receive(char *data, size_t size, size_t count, void *arg)
{
  struct st_reply *reply= (struct st_reply*) arg;
  size_t length= size * count;

  if (length > MAX_REPLY_LENGTH - reply->body.length)
    set_fault(reply->fault, "the reply is larger than %u bytes",
              (uint) MAX_REPLY_LENGTH);
  else if (!append(reply->fault, &reply->body, data, length))
    return length;
  return length ? 0 : 1;
}


/*
  KILL can not wake up the thread. So do not wait for the whole transfer, and
  look now and then if the result is still wanted.
*/

static int transfer(FAULT *fault, MYSQL_THD thd, CURL *curl,
                    const char *curl_message)
{
  CURLM *multi= curl_multi_init();
  CURLMcode code;
  CURLMsg *message;
  int running= 1, left, res= 1;
  long status;

  if (!multi)
    return out_of_memory(fault);
  code= curl_multi_add_handle(multi, curl);
  while (!code && !(code= curl_multi_perform(multi, &running)) && running)
  {
    if (thd_kill_level(thd) != THD_IS_NOT_KILLED)
      goto end;                 /* the server reports it */
    code= curl_multi_poll(multi, NULL, 0, POLL_MILLISECONDS, NULL);
  }
  if (code)
    set_fault(fault, "%s", curl_multi_strerror(code));
  else if (!(message= curl_multi_info_read(multi, &left)))
    set_fault(fault, "the transfer has no result");
  else if (message->data.result != CURLE_OK)
    set_fault(fault, "%s", *curl_message ? curl_message :
                           curl_easy_strerror(message->data.result));
  else if (curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status) ||
           status != 200)
    set_fault(fault, "HTTP response code is %ld, not 200", status);
  else
    res= 0;

end:
  curl_multi_remove_handle(multi, curl);
  curl_multi_cleanup(multi);
  return res;
}


static int call_method(FAULT *fault, MYSQL_THD thd, MYSQL_PSM_ROUTINE handle,
                       const BUFFER *request, struct st_reply *reply)
{
  char message[CURL_ERROR_SIZE]= "";
  struct curl_slist *headers, *more;
  CURL *curl;
  int res= 1;

  /* Without "Expect:" libcurl waits for a permission to send large requests */
  headers= curl_slist_append(NULL, "Content-Type: text/xml");
  if (!headers || !(more= curl_slist_append(headers, "Expect:")) ||
      !(curl= curl_easy_init()))
  {
    curl_slist_free_all(headers);
    return out_of_memory(fault);
  }

  if (curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, message) ||
      curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L) ||
      curl_easy_setopt(curl, CURLOPT_URL, handle->url) ||
#if LIBCURL_VERSION_NUM >= 0x075700
      /*
        After a KILL do not wait for a name lookup, which has its own thread.
        This needs a libcurl which is never unloaded, see CMakeLists.txt
      */
      curl_easy_setopt(curl, CURLOPT_QUICK_EXIT, 1L) ||
#endif
      curl_easy_setopt(curl, CURLOPT_USERAGENT,
                       "MariaDB/" MYSQL_SERVER_VERSION) ||
      curl_easy_setopt(curl, CURLOPT_HTTPHEADER, more) ||
      curl_easy_setopt(curl, CURLOPT_POSTFIELDS, request->str) ||
      curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE,
                       (curl_off_t) request->length) ||
      curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, receive) ||
      curl_easy_setopt(curl, CURLOPT_WRITEDATA, reply) ||
      (handle->user &&
       (curl_easy_setopt(curl, CURLOPT_HTTPAUTH, (long) CURLAUTH_BASIC) ||
        curl_easy_setopt(curl, CURLOPT_USERNAME, handle->user) ||
        curl_easy_setopt(curl, CURLOPT_PASSWORD, handle->password))))
    set_fault(fault, "libcurl does not accept an option");
  else
    res= transfer(fault, thd, curl, message);

  curl_easy_cleanup(curl);
  curl_slist_free_all(headers);
  return res;
}


static int xmlrpc_plugin_execute(MYSQL_PSM_ROUTINE handle,
                                 MYSQL_PSM_CONTEXT context)
{
  FAULT fault;
  BUFFER request= { NULL, 0, 0 };
  struct st_reply reply= { { NULL, 0, 0 }, &fault };
  VALUE result;
  int res;

  if (!context->no_sql)
  {
    report("the routine must be declared NO SQL");
    return -1;
  }

  *fault.message= 0;
  memset(&result, 0, sizeof(result));
  res= build_request(&fault, &request, context, handle->method_name) ||
       call_method(&fault, context->thd, handle, &request, &reply);
  free(request.str);
  res= res || parse_reply(&fault, &reply.body, &result);
  free(reply.body.str);
  res= res || store_result(&fault, context, &result);
  free_value(&result);

  /* The server reports a KILL itself */
  if (*fault.message && thd_kill_level(context->thd) == THD_IS_NOT_KILLED)
    report(fault.message);
  return res ? -1 : 0;
}


/*
  Plugin type-specific descriptor
*/

static struct st_mysql_psmlanguage xmlrpc_plugin_descriptor=
{
  MariaDB_PSM_INTERFACE_VERSION,    /* interface version      */
  NULL,                             /* language: the plugin's name */
  PSM_FLAGS_FENCE_SUPPORTED,        /* psm_flags              */
  xmlrpc_plugin_find,               /* function resolution function */
  NULL,                             /* compile function */
  NULL,                             /* load_library: no libraries */
  xmlrpc_plugin_release,            /* function release function   */
  xmlrpc_plugin_execute,            /* execute function */
  NULL,                             /* close session function */
  NULL
};


/*
  Plugin library descriptor
*/

maria_declare_plugin(xmlrpc)
{
  MariaDB_PSM_PLUGIN,         /* type                            */
  &xmlrpc_plugin_descriptor,  /* descriptor                      */
  "XMLRPC",                   /* name                            */
  "Antony T Curtis",          /* author                          */
  "XML-RPC External Routines",/* description                     */
  PLUGIN_LICENSE_BSD,
  xmlrpc_plugin_init,         /* init function (when loaded)     */
  xmlrpc_plugin_deinit,       /* deinit function (when unloaded) */
  0x0100,                     /* version                         */
  NULL,                       /* status variables                */
  NULL,                       /* system variables                */
  "1.0",
  MariaDB_PLUGIN_MATURITY_EXPERIMENTAL
}
maria_declare_plugin_end;
