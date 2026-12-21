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
  SQL from external routines with the ordinary client library.

  The server exports a function mysql_real_connect(). The dynamic linker looks
  in the program first, so this function is called by every plugin, and by
  every library which a plugin loads, in place of the one in the client
  library. When a routine connects to localhost it gets a connection which
  runs its commands in the session of the caller, on the same thread. All
  other connections are made by the client library of the one who asks.

  The rest of the client library is used as it is. Two of the methods of the
  handle are ours: one gives a command to the server, and puts the reply where
  the library keeps what it has read ahead from a socket. The other one closes
  the connection. So the library has no reason to use its functions for input
  and output. Their table is not the same in all versions of the library.
  The capabilities of MariaDB, above the 32 bits of a handshake, are set in
  the extension of the handle, where the library's own handshake puts them.

  This file is compiled with the headers of MariaDB Connector/C. The server
  has another MYSQL structure for replication, and other names for its own
  functions, see mariadb_capi_rename.h.
*/

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <ma_global.h>
#include <mysql.h>
#include <errmsg.h>
#include <ma_pvio.h>
/* For the handle's extension. Its headers are C, with register in them */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wregister"
#include <ma_common.h>
#pragma GCC diagnostic pop
#include <dlfcn.h>
#include <errno.h>
#include <new>
#include <stdlib.h>
#include <string.h>
#include "psm_client.h"

#define PACKET_HEADER 4
#define ER_OPTION_PREVENTS_STATEMENT 1290       /* from the server */
#define CAPABILITIES (CLIENT_MYSQL | CLIENT_FOUND_ROWS |\
                      CLIENT_LONG_FLAG | CLIENT_CONNECT_WITH_DB |\
                      CLIENT_PROTOCOL_41 | CLIENT_TRANSACTIONS |\
                      CLIENT_SECURE_CONNECTION | CLIENT_MULTI_STATEMENTS |\
                      CLIENT_MULTI_RESULTS | CLIENT_PS_MULTI_RESULTS)
/*
  The flag of MariaDB above the 32 bits of a handshake. The library reads
  the type and format names of the columns whenever the server has them,
  and asks for them in every handshake, so this connection does too.
*/
#define EXTENDED_CAPABILITIES MARIADB_CLIENT_EXTENDED_METADATA

typedef MYSQL *(STDCALL *connect_ptr)(MYSQL *, const char *, const char *,
                                      const char *, const char *,
                                      unsigned int, const char *,
                                      unsigned long);
typedef int (STDCALL *optionsv_ptr)(MYSQL *, enum mysql_option, ...);
typedef int (STDCALL *get_optionv_ptr)(MYSQL *, enum mysql_option, void *, ...);
typedef void (STDCALL *charset_info_ptr)(MYSQL *, MY_CHARSET_INFO *);
typedef int (STDCALL *query_ptr)(MYSQL *, const char *);
typedef MYSQL_RES *(STDCALL *store_result_ptr)(MYSQL *);
typedef void (STDCALL *free_result_ptr)(MYSQL_RES *);
typedef int (STDCALL *next_result_ptr)(MYSQL *);

#define EXPORTED extern "C" __attribute__((visibility("default")))


namespace {

struct Wire
{
  struct st_mariadb_methods methods;    /* of the library, with two of ours */
  const struct st_mariadb_methods *library_methods;
  unsigned long long sql;
  unsigned int running;                 /* commands can be nested */
};


int handle_command(MYSQL *mysql, enum enum_server_command command,
                   const char *arg, size_t length, my_bool skip_check,
                   void *opt_arg);
void handle_close(MYSQL *mysql);


Wire *get_wire(MYSQL *mysql)
{
  return mysql->methods && mysql->methods->db_command == handle_command ?
         (Wire *) mysql->methods : NULL;
}


/*
  In place of all functions for input and output, which have different
  arguments. For a read or write this is an error.
*/
long no_transport(MARIADB_PVIO *)
{
  errno= EPIPE;
  return -1;
}

const struct Transport
{
  long (*function[32])(MARIADB_PVIO *);
  Transport()
  {
    for (unsigned int i= 0; i < 32; i++)
      function[i]= no_transport;
  }
} transport;


/* As the library does when a connection is lost */

void close_transport(MYSQL *mysql)
{
  NET *net= &mysql->net;
  if (net->pvio)
  {
    free(net->pvio->cache);
    free(net->pvio);
    net->pvio= NULL;
  }
  free(net->buff);
  net->buff= NULL;
}


/* Give the handle back to the library */

void end_wire(MYSQL *mysql, Wire *wire)
{
  psm_client_close(wire->sql);
  mysql->methods= wire->library_methods;
  delete wire;
}


void free_names(MYSQL *mysql)
{
  free(mysql->host_info);
  free(mysql->host);
  free(mysql->user);
  free(mysql->passwd);
  free(mysql->server_version);
  free(mysql->db);
  mysql->host_info= mysql->host= mysql->user= mysql->passwd=
    mysql->server_version= mysql->db= NULL;
}


void clear_error(NET *net)
{
  net->last_errno= 0;
  net->last_error[0]= 0;
  strcpy(net->sqlstate, "00000");
  net->error= 0;
}


/* For the library these bytes have come from the server */

bool set_reply(MARIADB_PVIO *pvio, const unsigned char *reply, size_t length)
{
  uchar *copy= NULL;
  if (length && !(copy= (uchar *) malloc(length)))
    return true;
  if (length)
    memcpy(copy, reply, length);
  free(pvio->cache);
  pvio->cache= pvio->cache_pos= copy;
  pvio->cache_size= length;
  return false;
}


/*
  Read the only packet of a short reply. The library has a function for this,
  but does not export it.
*/

int read_reply(MYSQL *mysql)
{
  NET *net= &mysql->net;
  MARIADB_PVIO *pvio= net->pvio;
  const uchar *packet= pvio->cache;
  char sqlstate[6]= "HY000";
  size_t length;

  if (pvio->cache_size <= PACKET_HEADER ||
      (length= packet[0] | packet[1] << 8 | (size_t) packet[2] << 16) >
      pvio->cache_size - PACKET_HEADER || length >= net->max_packet)
  {
    mysql->methods->set_error(mysql, CR_MALFORMED_PACKET, "HY000", 0);
    return 1;
  }
  memcpy(net->buff, packet + PACKET_HEADER, length);
  net->buff[length]= 0;
  net->read_pos= net->buff;
  mysql->packet_length= length;
  pvio->cache_pos+= PACKET_HEADER + length;

  if (net->buff[0] == 0xff && length > 2)
  {
    const char *text= (const char *) net->buff + 3;
    if (*text == '#' && length >= 9)
    {
      memcpy(sqlstate, text + 1, 5);
      text+= 6;
    }
    mysql->methods->set_error(mysql, net->buff[1] | net->buff[2] << 8,
                              sqlstate, "%s", text);
    return 1;
  }
  return 0;
}


/*
  Run a command in the session, as the library sends one and reads the reply.

  The handle can be used again before this returns, by a routine which the
  command has called. So nothing in it is kept over the call, and what the
  library expects after it has sent a command is set at the end.
*/

int handle_command(MYSQL *mysql, enum enum_server_command command,
                   const char *arg, size_t length, my_bool skip_check,
                   void *)
{
  Wire *wire= get_wire(mysql);
  NET *net= &mysql->net;
  unsigned char small_packet[1024], *packet= small_packet;
  const unsigned char *reply= NULL;
  size_t reply_length= 0;
  unsigned int server_status;
  int error;

  if (command == COM_QUIT)
    return 0;
  if (!net->pvio)
  {
    mysql->methods->set_error(mysql, CR_SERVER_GONE_ERROR, "HY000", 0);
    return 1;
  }
  if (mysql->status != MYSQL_STATUS_READY ||
      mysql->server_status & SERVER_MORE_RESULTS_EXIST)
  {
    mysql->methods->set_error(mysql, CR_COMMANDS_OUT_OF_SYNC, "HY000", 0);
    return -1;
  }

  if (!arg)
  {
    arg= "";
    length= 0;
  }
  else if (!length)
    length= strlen(arg);
  if (length >= sizeof(small_packet) &&
      !(packet= (unsigned char *) malloc(length + 1)))
  {
    mysql->methods->set_error(mysql, CR_OUT_OF_MEMORY, "HY000", 0);
    return -1;
  }
  packet[0]= (unsigned char) command;
  memcpy(packet + 1, arg, length);

  server_status= mysql->server_status;
  wire->running++;
  error= psm_client_command(wire->sql, packet, length + 1, &reply,
                            &reply_length);
  wire->running--;
  if (packet != small_packet)
    free(packet);

  if (!net->pvio)
  {
    /* An inner routine had an error with the handle, which ended it */
    mysql->methods->set_error(mysql, CR_SERVER_GONE_ERROR, "HY000", 0);
    return 1;
  }

  mysql->status= MYSQL_STATUS_READY;
  mysql->server_status= server_status;
  mysql->affected_rows= ~0ULL;
  mysql->info= NULL;
  net->read_pos= net->write_pos= net->buff;
  clear_error(net);

  if (error > 0 && !wire->running)
  {
    /* The routine which made the connection has returned */
    close_transport(mysql);
    mysql->methods->set_error(mysql, CR_SERVER_GONE_ERROR, "HY000", 0);
    return 1;
  }
  if (error > 0)
  {
    mysql->methods->set_error(mysql, ER_OPTION_PREVENTS_STATEMENT, "HY000",
                              "The running routine can not use this connection");
    return 1;
  }
  if (error || set_reply(net->pvio, reply, reply_length))
  {
    mysql->methods->set_error(mysql, CR_OUT_OF_MEMORY, "HY000", 0);
    return 1;
  }
  return skip_check ? 0 : read_reply(mysql);
}


void handle_close(MYSQL *mysql)
{
  Wire *wire= get_wire(mysql);
  if (wire->running)
    psm_client_in_use();
  wire->library_methods->db_close(mysql);
  end_wire(mysql, wire);
}


char *copy_string(const char *str)
{
  return strdup(str ? str : "");
}


/* The client library of the one who has called us */

class Library
{
  void *m_handle;
public:
  Library(void *address, const void *self) :m_handle(NULL)
  {
    Dl_info info;
    if (dladdr(address, &info) && info.dli_fname)
      m_handle= dlopen(info.dli_fname, RTLD_LAZY | RTLD_NOLOAD);
    if (!find("mysql_real_connect") ||
        (const void *) find("mysql_real_connect") == self)
    {
      close();
      m_handle= dlopen("libmariadb.so.3", RTLD_LAZY | RTLD_NOLOAD);
    }
  }
  ~Library() { close(); }
  void close()
  {
    if (m_handle)
      dlclose(m_handle);
    m_handle= NULL;
  }
  void *find(const char *name) const
  { return m_handle ? dlsym(m_handle, name) : NULL; }
};


/* As mysql_real_connect() does after the handshake. Returns true on error */

bool start_session(MYSQL *mysql, const char *db, const Library &library)
{
  get_optionv_ptr get_optionv= (get_optionv_ptr)
    library.find("mysql_get_optionv");
  char **init= NULL;
  unsigned int init_count= 0;
  query_ptr query= (query_ptr) library.find("mysql_query");
  store_result_ptr store= (store_result_ptr) library.find("mysql_store_result");
  free_result_ptr free_result= (free_result_ptr)
    library.find("mysql_free_result");
  next_result_ptr next_result= (next_result_ptr)
    library.find("mysql_next_result");

  if (db && *db)
  {
    if (handle_command(mysql, COM_INIT_DB, db, strlen(db), 0, NULL))
      return true;
    free(mysql->db);
    mysql->db= strdup(db);
  }

  if (query && store && free_result && next_result && get_optionv &&
      !get_optionv(mysql, MYSQL_INIT_COMMAND, &init, &init_count))
  {
    for (unsigned int i= 0; init && i < init_count; i++)
    {
      int status;
      if (query(mysql, init[i]))
        return true;
      do
      {
        MYSQL_RES *result= store(mysql);
        if (result)
          free_result(result);
        else if (mysql->net.last_errno)
          return true;
      } while (!(status= next_result(mysql)));
      if (status > 0)
        return true;
    }
  }
  return false;
}


MYSQL *connect_session(MYSQL *mysql, const char *user, const char *db,
                       unsigned long flags, const Library &library)
{
  const struct st_mariadb_methods *methods= mysql->methods;
  optionsv_ptr optionsv= (optionsv_ptr) library.find("mysql_optionsv");
  charset_info_ptr charset_info= (charset_info_ptr)
    library.find("mysql_get_character_set_info");
  Psm_client_info info;
  MY_CHARSET_INFO cs;
  MARIADB_PVIO *pvio;
  NET *net= &mysql->net;
  Wire *wire;
  int error;

  if (net->pvio)
  {
    methods->set_error(mysql, CR_ALREADY_CONNECTED, "HY000", 0);
    return NULL;
  }

  /* The library calls this without a look, and it is set when it connects */
  optionsv(mysql, MARIADB_OPT_STATUS_CALLBACK, NULL, NULL);

  if (mysql->options.charset_name)
  {
    typedef const struct ma_charset_info_st *(*by_name_ptr)(const char *);
    by_name_ptr by_name= (by_name_ptr)
      library.find("mariadb_get_charset_by_name");
    const struct ma_charset_info_st *charset=
      by_name ? by_name(mysql->options.charset_name) : NULL;
    if (charset)
      mysql->charset= charset;
  }
  charset_info(mysql, &cs);

  flags= (flags | mysql->options.client_flag | CLIENT_PROTOCOL_41 |
          CLIENT_TRANSACTIONS | CLIENT_SECURE_CONNECTION |
          CLIENT_MULTI_RESULTS | CLIENT_PS_MULTI_RESULTS) & CAPABILITIES;

  wire= new (std::nothrow) Wire();
  pvio= (MARIADB_PVIO *) calloc(1, sizeof(MARIADB_PVIO));
  net->max_packet= 8192;
  net->buff= (unsigned char *) calloc(1, net->max_packet);
  if (!wire || !pvio || !net->buff)
  {
    error= -1;
    goto err;
  }

  if ((error= psm_client_open(flags | EXTENDED_CAPABILITIES, cs.number,
                              &wire->sql, &info)))
    goto err;

  wire->running= 0;
  wire->library_methods= methods;
  wire->methods= *methods;
  wire->methods.db_command= handle_command;
  wire->methods.db_close= handle_close;
  mysql->methods= &wire->methods;

  pvio->methods= (PVIO_METHODS *) &transport;
  pvio->mysql= mysql;
  pvio->set_error= methods->set_error;
  pvio->type= PVIO_TYPE_UNIXSOCKET;

  net->pvio= pvio;
  net->fd= MARIADB_INVALID_SOCKET;
  net->buff_end= net->buff + net->max_packet;
  net->write_pos= net->read_pos= net->buff;
  net->max_packet_size= mysql->options.max_allowed_packet ?
                        mysql->options.max_allowed_packet : 1024L * 1024 * 1024;
  clear_error(net);

  mysql->host_info= copy_string("In the session of the caller");
  mysql->host= copy_string("localhost");
  mysql->user= copy_string(user);
  mysql->passwd= copy_string(NULL);
  mysql->server_version= copy_string(info.server_version);
  mysql->db= info.db ? strdup(info.db) : NULL;
  mysql->unix_socket= NULL;
  mysql->port= 0;
  mysql->protocol_version= 10;
  mysql->thread_id= info.thread_id;
  mysql->server_status= info.server_status;
  mysql->server_language= cs.number;
  mysql->server_capabilities= CAPABILITIES;
  mysql->client_flag= flags;
  mysql->extension->mariadb_server_capabilities= EXTENDED_CAPABILITIES >> 32;
  mysql->extension->mariadb_client_flag= EXTENDED_CAPABILITIES >> 32;
  mysql->options.reconnect= 0;
  mysql->status= MYSQL_STATUS_READY;

  if (!start_session(mysql, db, library))
    return mysql;

  /* The error stays in the handle */
  close_transport(mysql);
  end_wire(mysql, wire);
  free_names(mysql);
  return NULL;

err:
  delete wire;
  free(pvio);
  free(net->buff);
  net->buff= NULL;
  if (error > 0)
    methods->set_error(mysql, ER_OPTION_PREVENTS_STATEMENT, "HY000",
                       "A routine with NO SQL can not connect to its session");
  else
    methods->set_error(mysql, CR_OUT_OF_MEMORY, "HY000", 0);
  return NULL;
}

} // namespace


EXPORTED MYSQL *STDCALL
mysql_real_connect(MYSQL *mysql, const char *host, const char *user,
                   const char *passwd, const char *db, unsigned int port,
                   const char *unix_socket, unsigned long flags)
{
  Library library(__builtin_return_address(0),
                  (const void *) &mysql_real_connect);
  connect_ptr real= (connect_ptr) library.find("mysql_real_connect");

  /*
    The host is the only thing which counts, as in 5.5. The handle must be one
    of the library which we know.
  */
  if (mysql && library.find("mariadb_get_infov") &&
      library.find("mysql_optionsv"))
  {
    const char *to= host && *host ? host : mysql->options.host;
    Wire *old_wire= get_wire(mysql);
    if (old_wire && !mysql->net.pvio)
    {
      if (old_wire->running)
      {
        /* A calling routine is still inside of a command with the handle */
        mysql->methods->set_error(mysql, CR_ALREADY_CONNECTED, "HY000", 0);
        return NULL;
      }
      /* Connect again with the handle of a connection which has ended */
      end_wire(mysql, old_wire);
      free_names(mysql);
    }
    if (psm_client_in_routine() && (!to || !*to || !strcmp(to, "localhost")) &&
        mysql->options.protocol != MYSQL_PROTOCOL_TCP &&
        mysql->options.methods_to_use != MYSQL_OPT_USE_REMOTE_CONNECTION)
      return connect_session(mysql, user, db ? db : mysql->options.db, flags,
                             library);
  }

  return real ? real(mysql, host, user, passwd, db, port, unix_socket, flags) :
                NULL;
}


/*
  It ends the library for the whole process. DBD::MariaDB calls it when the
  last connection of a Perl interpreter is closed, but here are interpreters
  of other sessions which go on, so the library stays until the server ends.
*/

EXPORTED void STDCALL mysql_server_end(void)
{
}
