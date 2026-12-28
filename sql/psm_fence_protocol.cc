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

/* The protocol between the server and a fence process: see the header */

#include "psm_fence_protocol.h"
#include <my_byteorder.h>
#include <my_sys.h>
#include <string.h>
#ifndef _WIN32
#include <sys/socket.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#ifdef __sun
#include <ucred.h>
#endif
#endif

/*
  A message's header: the length of what follows, the type and the call id.
  A length past this is a broken channel, not a message.
*/
static const size_t header_length= 4 + 1 + 8;
static const size_t max_message_length= (size_t) 1 << 30;


void Psm_fence_writer::u32(uint32 nr)
{
  char buf[4];
  int4store(buf, nr);
  m_buffer.append(buf, 4);
}


void Psm_fence_writer::u64(uint64 nr)
{
  char buf[8];
  int8store(buf, nr);
  m_buffer.append(buf, 8);
}


void Psm_fence_writer::f64(double nr)
{
  char buf[8];
  float8store(buf, nr);
  m_buffer.append(buf, 8);
}


void Psm_fence_writer::bytes(const void *str, size_t length)
{
  u64(length);
  m_buffer.append((const char *) str, length);
}


/* kind, type, flags, then what the kind needs */

void Psm_fence_writer::value(const Psm_fence_value &value)
{
  u8(value.kind);
  u32((uint32) value.type);
  u8((value.is_null ? 1 : 0) | (value.is_unsigned ? 2 : 0));
  switch (value.kind) {
  case PSM_FENCE_VALUE_NULL:
    break;
  case PSM_FENCE_VALUE_INTEGER:
    i64(value.integer);
    break;
  case PSM_FENCE_VALUE_REAL:
    f64(value.real);
    break;
  case PSM_FENCE_VALUE_TIME:
    u32(value.time.year);
    u32(value.time.month);
    u32(value.time.day);
    u32(value.time.hour);
    u32(value.time.minute);
    u32(value.time.second);
    u64(value.time.second_part);
    u8(value.time.neg);
    u32((uint32) value.time.time_type);
    break;
  case PSM_FENCE_VALUE_STRING:
    bytes(value.str, value.length);
    u32(value.charset_number);
    break;
  }
}


bool Psm_fence_reader::u8(uint8 *nr)
{
  if (need(1))
    return true;
  *nr= *m_pos++;
  return false;
}


bool Psm_fence_reader::u32(uint32 *nr)
{
  if (need(4))
    return true;
  *nr= uint4korr(m_pos);
  m_pos+= 4;
  return false;
}


bool Psm_fence_reader::u64(uint64 *nr)
{
  if (need(8))
    return true;
  *nr= uint8korr(m_pos);
  m_pos+= 8;
  return false;
}


bool Psm_fence_reader::f64(double *nr)
{
  if (need(8))
    return true;
  float8get(*nr, m_pos);
  m_pos+= 8;
  return false;
}


bool Psm_fence_reader::bytes(const char **str, size_t *length)
{
  uint64 n;
  if (u64(&n) || need((size_t) n))
  {
    m_pos= m_end;               // what follows is not to be trusted either
    return true;
  }
  *str= (const char *) m_pos;
  *length= (size_t) n;
  m_pos+= n;
  return false;
}


bool Psm_fence_reader::value(Psm_fence_value *value)
{
  uint8 kind, flags, neg;
  uint32 type, year, month, day, hour, minute, second, time_type;
  uint64 second_part;

  memset((void *) value, 0, sizeof(*value));
  if (u8(&kind) || u32(&type) || u8(&flags))
    return true;
  value->type= (int) type;
  value->is_null= flags & 1;
  value->is_unsigned= (flags & 2) != 0;
  switch (kind) {
  case PSM_FENCE_VALUE_NULL:
    break;
  case PSM_FENCE_VALUE_INTEGER:
    if (i64((int64 *) &value->integer))
      return true;
    break;
  case PSM_FENCE_VALUE_REAL:
    if (f64(&value->real))
      return true;
    break;
  case PSM_FENCE_VALUE_TIME:
    if (u32(&year) || u32(&month) || u32(&day) || u32(&hour) ||
        u32(&minute) || u32(&second) || u64(&second_part) || u8(&neg) ||
        u32(&time_type))
      return true;
    value->time.year= year;
    value->time.month= month;
    value->time.day= day;
    value->time.hour= hour;
    value->time.minute= minute;
    value->time.second= second;
    value->time.second_part= (ulong) second_part;
    value->time.neg= neg;
    value->time.time_type= (enum enum_mysql_timestamp_type) (int32) time_type;
    break;
  case PSM_FENCE_VALUE_STRING:
    if (bytes(&value->str, &value->length) || u32(&value->charset_number))
      return true;
    break;
  default:
    return true;
  }
  value->kind= (Psm_fence_value_kind) kind;
  return false;
}


/* After a timeout, whether to wait on: see Psm_fence_channel::set_stop() */
static bool wait_on(Vio *vio, const std::function<bool()> &stop)
{
  return stop && vio_was_timeout(vio) && !stop();
}


static bool write_all(Vio *vio, const uchar *buf, size_t length,
                      const std::function<bool()> &stop)
{
  while (length)
  {
    size_t written= vio_write(vio, buf, length);
    if (written == (size_t) -1 && wait_on(vio, stop))
      continue;
    if (written == (size_t) -1 || written == 0)
      return true;
    buf+= written;
    length-= written;
  }
  return false;
}


static bool read_all(Vio *vio, uchar *buf, size_t length,
                     const std::function<bool()> &stop)
{
  while (length)
  {
    size_t got= vio_read(vio, buf, length);
    if (got == (size_t) -1 && wait_on(vio, stop))
      continue;
    if (got == (size_t) -1 || got == 0)
      return true;
    buf+= got;
    length-= got;
  }
  return false;
}


bool Psm_fence_channel::set_stop(std::function<bool()> stop)
{
  m_stop= std::move(stop);
  return vio_timeout(m_vio, 0, 1) || vio_timeout(m_vio, 1, 1);
}


/* The largest body which is sent with its header in one write */
static const size_t small_message= 4096;


bool Psm_fence_channel::send(Psm_fence_msg type, uint64 call_id,
                             const Psm_fence_writer &body)
{
  const std::string &buf= body.buffer();
  uchar head[header_length];
  if (buf.size() + header_length - 4 > max_message_length)
    return true;
  int4store(head, (uint32) (buf.size() + header_length - 4));
  head[4]= (uchar) type;
  int8store(head + 5, call_id);
  /*
    One write for a small message, as a call is a few of them each way and
    a write is a system call: with two, a call costs half as much again.
  */
  if (buf.size() <= small_message)
  {
    uchar message[header_length + small_message];
    memcpy(message, head, header_length);
    memcpy(message + header_length, buf.data(), buf.size());
    std::lock_guard<std::mutex> guard(m_send_lock);
    return write_all(m_vio, message, header_length + buf.size(), m_stop);
  }
  std::lock_guard<std::mutex> guard(m_send_lock);
  return write_all(m_vio, head, header_length, m_stop) ||
         write_all(m_vio, (const uchar *) buf.data(), buf.size(), m_stop);
}


int Psm_fence_channel::receive(Psm_fence_msg *type, uint64 *call_id,
                               std::string *body, int timeout_ms)
{
  uchar head[header_length];
  if (timeout_ms >= 0)
  {
    int ready= vio_io_wait(m_vio, VIO_IO_EVENT_READ, timeout_ms);
    if (ready == 0)
      return 1;
    if (ready < 0)
      return -1;
  }
  if (read_all(m_vio, head, header_length, m_stop))
    return -1;
  size_t length= uint4korr(head);
  if (length < header_length - 4 || length > max_message_length)
    return -1;
  *type= (Psm_fence_msg) head[4];
  *call_id= uint8korr(head + 5);
  body->resize(length - (header_length - 4));
  if (body->size() &&
      read_all(m_vio, (uchar *) &(*body)[0], body->size(), m_stop))
    return -1;
  return 0;
}


#ifndef _WIN32
#if !defined(SOCK_CLOEXEC) || !defined(MSG_CMSG_CLOEXEC)
/* Where SOCK_CLOEXEC and MSG_CMSG_CLOEXEC are not, as on macOS */
static void set_cloexec(int fd)
{
  int flags= fcntl(fd, F_GETFD);
  if (flags >= 0)
    fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
}
#endif


int psm_fence_socketpair(int fd[2])
{
#ifdef SOCK_CLOEXEC
  return socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fd);
#else
  if (socketpair(AF_UNIX, SOCK_STREAM, 0, fd))
    return -1;
  set_cloexec(fd[0]);
  set_cloexec(fd[1]);
  return 0;
#endif
}
#endif


bool psm_fence_pair(Vio **parent, my_socket *child)
{
#ifdef _WIN32
  return true;
#else
  int fd[2];
  if (psm_fence_socketpair(fd))
    return true;
  if (!(*parent= vio_new(fd[0], VIO_TYPE_SOCKET, 0)))
  {
    close(fd[0]);
    close(fd[1]);
    return true;
  }
  *child= fd[1];
  return false;
#endif
}


#ifndef _WIN32
bool psm_fence_send_fd(my_socket socket, int fd)
{
  char byte= 0;
  struct iovec iov= { &byte, 1 };
  union
  {
    struct cmsghdr header;
    char buffer[CMSG_SPACE(sizeof(int))];
  } control;
  struct msghdr message;
  ssize_t sent;
  memset(&message, 0, sizeof(message));
  memset(&control, 0, sizeof(control));
  message.msg_iov= &iov;
  message.msg_iovlen= 1;
  message.msg_control= control.buffer;
  message.msg_controllen= sizeof(control.buffer);
  struct cmsghdr *c= CMSG_FIRSTHDR(&message);
  c->cmsg_level= SOL_SOCKET;
  c->cmsg_type= SCM_RIGHTS;
  c->cmsg_len= CMSG_LEN(sizeof(int));
  memcpy(CMSG_DATA(c), &fd, sizeof(int));
  do
    sent= sendmsg(socket, &message, 0);
  while (sent < 0 && errno == EINTR);
  return sent != 1;
}


int psm_fence_receive_fd(my_socket socket)
{
  char byte;
  struct iovec iov= { &byte, 1 };
  union
  {
    struct cmsghdr header;
    char buffer[CMSG_SPACE(sizeof(int))];
  } control;
  struct msghdr message;
  ssize_t got;
  int fd= -1, count= 0;
  memset(&message, 0, sizeof(message));
  memset(&control, 0, sizeof(control));
  message.msg_iov= &iov;
  message.msg_iovlen= 1;
  message.msg_control= control.buffer;
  message.msg_controllen= sizeof(control.buffer);
  /* The socket may be one which doesn't block: the server's end */
  for (int waited= 0;;)
  {
#ifdef MSG_CMSG_CLOEXEC
    got= recvmsg(socket, &message, MSG_CMSG_CLOEXEC);
#else
    got= recvmsg(socket, &message, 0);
#endif
    if (got >= 0 || errno == EINTR)
    {
      if (got >= 0)
        break;
      continue;
    }
    if ((errno != EAGAIN && errno != EWOULDBLOCK) || waited++ >= 10)
      break;
    struct pollfd ready= { socket, POLLIN, 0 };
    poll(&ready, 1, 1000);
  }
  for (struct cmsghdr *c= CMSG_FIRSTHDR(&message); c;
       c= CMSG_NXTHDR(&message, c))
    if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS)
      /* The space can be enough for two: none is kept then, nor left open */
      for (size_t at= CMSG_LEN(0); at + sizeof(int) <= c->cmsg_len;
           at+= sizeof(int))
      {
        if (fd >= 0)
          close(fd);
        memcpy(&fd, (char *) c + at, sizeof(int));
        count++;
      }
  if (fd >= 0 && (got != 1 || count != 1))
  {
    close(fd);
    return -1;
  }
#ifndef MSG_CMSG_CLOEXEC
  if (fd >= 0)
    set_cloexec(fd);
#endif
  return fd;
}


bool psm_fence_peer_uid(my_socket socket, uid_t *uid)
{
#if defined(__linux__)
  struct ucred cred;
  socklen_t length= sizeof(cred);
  if (getsockopt(socket, SOL_SOCKET, SO_PEERCRED, &cred, &length) ||
      length != sizeof(cred) || cred.uid == (uid_t) -1)
    return true;
  *uid= cred.uid;
  return false;
#elif defined(__sun)
  ucred_t *cred= NULL;
  if (getpeerucred(socket, &cred))
    return true;
  *uid= ucred_geteuid(cred);
  ucred_free(cred);
  return *uid == (uid_t) -1;
#else
  gid_t gid;                    // the BSDs, macOS and AIX
  return getpeereid(socket, uid, &gid) != 0;
#endif
}
#endif
