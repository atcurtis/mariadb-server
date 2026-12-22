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

/* The protocol between the server and a fence process, over a socket pair */

#include <my_global.h>
#include <my_sys.h>
#include <tap.h>
#include <thread>
#include <string.h>
#include "psm_fence_protocol.h"

static const int types[]=
{
  PSM_FENCE_HELLO, PSM_FENCE_SESSION, PSM_FENCE_FIND, PSM_FENCE_COMPILE,
  PSM_FENCE_EXECUTE, PSM_FENCE_RELEASE, PSM_FENCE_CLOSE_SESSION,
  PSM_FENCE_KILL, PSM_FENCE_REPLY, PSM_FENCE_OPS, PSM_FENCE_SQL_OPEN,
  PSM_FENCE_SQL_COMMAND, PSM_FENCE_SQL_CLOSE, PSM_FENCE_TIME_TO_SECONDS,
  PSM_FENCE_SECONDS_TO_TIME
};
static const int type_count= sizeof(types) / sizeof(types[0]);

/* One value of each kind */
static void sample_values(Psm_fence_value *v, const char *text, size_t length)
{
  memset((void *) v, 0, sizeof(*v) * 6);
  v[0].kind= PSM_FENCE_VALUE_NULL;
  v[0].type= MYSQL_TYPE_LONG;
  v[0].is_null= true;
  v[1].kind= PSM_FENCE_VALUE_INTEGER;
  v[1].type= MYSQL_TYPE_LONGLONG;
  v[1].integer= LLONG_MIN;
  v[2].kind= PSM_FENCE_VALUE_INTEGER;
  v[2].type= MYSQL_TYPE_LONGLONG;
  v[2].is_unsigned= true;
  v[2].integer= (long long) ULLONG_MAX;
  v[3].kind= PSM_FENCE_VALUE_REAL;
  v[3].type= MYSQL_TYPE_DOUBLE;
  v[3].real= 1.5e300;
  v[4].kind= PSM_FENCE_VALUE_TIME;
  v[4].type= MYSQL_TYPE_DATETIME;
  v[4].time.year= 2026; v[4].time.month= 12; v[4].time.day= 22;
  v[4].time.hour= 23; v[4].time.minute= 59; v[4].time.second= 58;
  v[4].time.second_part= 123456; v[4].time.neg= 1;
  v[4].time.time_type= MYSQL_TIMESTAMP_DATETIME;
  v[5].kind= PSM_FENCE_VALUE_STRING;
  v[5].type= MYSQL_TYPE_VARCHAR;
  v[5].str= text;
  v[5].length= length;
  v[5].charset_number= 45;
}

static bool same(const Psm_fence_value &a, const Psm_fence_value &b)
{
  if (a.kind != b.kind || a.type != b.type || a.is_null != b.is_null ||
      a.is_unsigned != b.is_unsigned)
    return false;
  switch (a.kind) {
  case PSM_FENCE_VALUE_NULL:
    return true;
  case PSM_FENCE_VALUE_INTEGER:
    return a.integer == b.integer;
  case PSM_FENCE_VALUE_REAL:
    return a.real == b.real;
  case PSM_FENCE_VALUE_TIME:
    return a.time.year == b.time.year && a.time.month == b.time.month &&
           a.time.day == b.time.day && a.time.hour == b.time.hour &&
           a.time.minute == b.time.minute && a.time.second == b.time.second &&
           a.time.second_part == b.time.second_part &&
           a.time.neg == b.time.neg && a.time.time_type == b.time.time_type;
  case PSM_FENCE_VALUE_STRING:
    return a.length == b.length && a.charset_number == b.charset_number &&
           !memcmp(a.str, b.str, a.length);
  }
  return false;
}

/* Writes the values, and some plain fields, as the body of a message */
static void write_body(Psm_fence_writer *w, const Psm_fence_value *v, int n)
{
  w->u8(200);
  w->u32(4000000000U);
  w->u64(ULLONG_MAX - 1);
  w->i64(LLONG_MIN + 1);
  w->f64(-0.25);
  w->bytes("abc", 3);
  for (int i= 0; i < n; i++)
    w->value(v[i]);
}

static bool read_body(Psm_fence_reader *r, const Psm_fence_value *v, int n)
{
  uint8 a; uint32 b; uint64 c; int64 d; double e;
  const char *s; size_t sl;
  if (r->u8(&a) || r->u32(&b) || r->u64(&c) || r->i64(&d) || r->f64(&e) ||
      r->bytes(&s, &sl))
    return false;
  if (a != 200 || b != 4000000000U || c != ULLONG_MAX - 1 ||
      d != LLONG_MIN + 1 || e != -0.25 || sl != 3 || memcmp(s, "abc", 3))
    return false;
  for (int i= 0; i < n; i++)
  {
    Psm_fence_value got;
    if (r->value(&got) || !same(got, v[i]))
      return false;
  }
  return r->at_end();
}

int main(int argc __attribute__((unused)), char **argv)
{
  MY_INIT(argv[0]);
  plan(2 * type_count + 5);

  Vio *parent;
  my_socket child_fd;
  if (psm_fence_pair(&parent, &child_fd))
    BAIL_OUT("psm_fence_pair() failed");
  Vio *child= vio_new(child_fd, VIO_TYPE_SOCKET, 0);
  Psm_fence_channel server(parent), fence(child);

  Psm_fence_value v[6];
  sample_values(v, "gr\xC3\xBC\xC3\x9F", 6);

  for (int t= 0; t < type_count; t++)
  {
    Psm_fence_writer w;
    write_body(&w, v, 6);
    Psm_fence_msg type;
    uint64 call_id;
    std::string body;
    bool sent= !server.send((Psm_fence_msg) types[t], 1000 + t, w);
    ok(sent && fence.receive(&type, &call_id, &body, 1000) == 0 &&
       type == types[t] && call_id == (uint64) (1000 + t),
       "message type %d arrives with its call id", types[t]);
    Psm_fence_reader r(body);
    ok(read_body(&r, v, 6), "the body of message type %d reads back",
       types[t]);
  }

  /* A message larger than a socket buffer, read while it is written */
  {
    size_t big_length= 20 * 1024 * 1024;
    char *big= (char *) malloc(big_length);
    for (size_t i= 0; i < big_length; i++)
      big[i]= (char) (i * 7 + i / 4096);
    Psm_fence_value bv[6];
    sample_values(bv, big, big_length);
    Psm_fence_writer w;
    write_body(&w, bv, 6);
    bool sent= false;
    std::thread writer([&]() { sent= !fence.send(PSM_FENCE_OPS, 7, w); });
    Psm_fence_msg type;
    uint64 call_id;
    std::string body;
    int rc= server.receive(&type, &call_id, &body, 5000);
    writer.join();
    Psm_fence_reader r(body);
    ok(sent && rc == 0 && type == PSM_FENCE_OPS && read_body(&r, bv, 6),
       "a 20 MB string arrives whole");
    free(big);
  }

  /* Nothing to read */
  {
    Psm_fence_msg type;
    uint64 call_id;
    std::string body;
    ok(server.receive(&type, &call_id, &body, 10) == 1,
       "receive() on an idle channel times out");
  }

  /* A body that says more than it has */
  {
    Psm_fence_writer w;
    w.u32(100);                     /* the length of bytes which aren't there */
    w.u8('x');
    Psm_fence_msg type;
    uint64 call_id;
    std::string body;
    server.send(PSM_FENCE_REPLY, 1, w);
    fence.receive(&type, &call_id, &body, 1000);
    Psm_fence_reader r(body);
    const char *s;
    size_t length;
    uint8 extra;
    ok(r.bytes(&s, &length) && r.u8(&extra),
       "a field longer than its message is an error, and so is what follows");
  }

  /* A value of an unknown kind */
  {
    Psm_fence_writer w;
    w.u8(99);
    w.u32(MYSQL_TYPE_LONG);
    w.u8(0);
    Psm_fence_msg type;
    uint64 call_id;
    std::string body;
    server.send(PSM_FENCE_REPLY, 1, w);
    fence.receive(&type, &call_id, &body, 1000);
    Psm_fence_reader r(body);
    Psm_fence_value got;
    ok(r.value(&got), "a value of an unknown kind is an error");
  }

  /* A message cut short by the end of the connection */
  {
    uchar head[4];
    int4store(head, 1000);          /* says 1000 bytes, then only 2 come */
    vio_write(child, head, 4);
    vio_write(child, (const uchar *) "ab", 2);
    vio_delete(child);
    Psm_fence_msg type;
    uint64 call_id;
    std::string body;
    ok(server.receive(&type, &call_id, &body, 1000) == -1,
       "a message cut short by a closed channel is an error, not a hang");
  }

  vio_delete(parent);
  my_end(0);
  return exit_status();
}
