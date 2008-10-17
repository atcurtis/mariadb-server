/* Copyright (C) 2002-2006 MySQL AB

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; version 2 of the License.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA */

#ifdef USE_PRAGMA_INTERFACE
#pragma interface			/* gcc class implementation */
#endif


class i_string;
class THD;
typedef struct st_mysql_field MYSQL_FIELD;
typedef struct st_mysql_rows MYSQL_ROWS;

class Protocol;

class Transport
{
protected:
  Protocol *const protocol;
public:
  Transport(Protocol *proto) :protocol(proto) {}
  virtual ~Transport() {}
  virtual void send_error_packet(THD *thd, uint sql_errno, const char *err)= 0;
  virtual void write_eof_packet(THD *thd, uint server_status, uint total_warn_count)= 0;
  virtual bool store_data(THD *thd, const uchar *from, size_t length)= 0;
  /*virtual bool store_data(THD *thd, const uchar *from, size_t length,
                          CHARSET_INFO *fromcs, CHARSET_INFO *tocs)= 0;*/
  virtual bool write(THD *thd)= 0;
  virtual bool send_fields(THD *thd, List<Item> *list, uint flags)= 0;
  virtual void send_ok(THD *thd, uint server_status, uint total_warn_count,
                       ha_rows affected_rows, ulonglong id,
                       const char *message)= 0;
  virtual void send_eof(THD *thd, uint server_status, uint total_warn_count)= 0;
  virtual int begin_dataset(THD *thd)= 0;
  virtual bool flush(THD *thd)= 0;
};

class Transport_net :public Transport
{
public:
  Transport_net(Protocol *proto) :Transport(proto) {}
  virtual void send_error_packet(THD *thd, uint sql_errno, const char *err);
  virtual void write_eof_packet(THD *thd, uint server_status, uint total_warn_count);
  virtual bool store_data(THD *thd, const uchar *from, size_t length);
  /*virtual bool store_data(THD *thd, const uchar *from, size_t length,
                          CHARSET_INFO *fromcs, CHARSET_INFO *tocs);*/
  virtual bool write(THD *thd);
  virtual bool send_fields(THD *thd, List<Item> *list, uint flags);
  virtual void send_ok(THD *thd, uint server_status, uint total_warn_count,
                       ha_rows affected_rows,ulonglong id,const char *message);
  virtual void send_eof(THD *thd, uint server_status, uint total_warn_count);
  virtual int begin_dataset(THD *thd) { return 0; }
  virtual bool flush(THD *thd);
};

class Protocol
{
protected:
  THD	 *thd;
  String *packet;
  String *convert;
#ifndef DBUG_OFF
  uint field_pos;
  enum enum_field_types *field_types;
#endif
  uint field_count;
  Transport * const transport;
  void send_error_packet(uint sql_errno, const char *err)
  { transport->send_error_packet(thd, sql_errno, err); }
  void write_eof_packet(uint server_status, uint total_warn_count)
  { transport->write_eof_packet(thd, server_status, total_warn_count); }
  bool store_data(const uchar *from, size_t length)
  { return transport->store_data(thd, from, length); }
  /*bool store_data(const uchar *from, size_t length,
                  CHARSET_INFO *fromcs, CHARSET_INFO *tocs)
  { return transport->store_data(thd, from, length, fromcs, tocs); }*/
  bool store_string_aux(const char *from, size_t length,
                        CHARSET_INFO *fromcs, CHARSET_INFO *tocs);
  friend void net_send_error(THD *, uint, const char *);
  friend void net_printf_error(THD *, uint, ...);
  friend class Transport;
  friend class Transport_net;
  friend class Transport_embedded;
  friend class Transport_emb_binary;
  friend class Transport_sp_external;
  friend class Transport_spext_binary;
public:
  Protocol(Transport *trans)
    :thd(0), packet(0), convert(0),
#ifndef DBUG_OFF
     field_pos(0), field_types(0),
#endif
     field_count(0), transport(trans) {}
  virtual ~Protocol() {}
  void init(THD* thd_arg);

  enum { SEND_NUM_ROWS= 1, SEND_DEFAULTS= 2, SEND_EOF= 4 };
  bool send_fields(List<Item> *list, uint flags)
  { return transport->send_fields(thd, list, flags); }
  void send_ok(uint server_status, uint total_warn_count,
               ha_rows affected_rows, ulonglong id, const char *message)
  { transport->send_ok(thd, server_status, total_warn_count,
                       affected_rows, id, message); }
  void send_eof(uint server_status, uint total_warn_count)
  { transport->send_eof(thd, server_status, total_warn_count); }

  bool store(I_List<i_string> *str_list);
  bool store(const char *from, CHARSET_INFO *cs);
  String *storage_packet() { return packet; }
  inline void free() { packet->free(); }
  bool write()
  { return transport->write(thd); }
  inline  bool store(int from)
  { return store_long((longlong) from); }
  inline  bool store(uint32 from)
  { return store_long((longlong) from); }
  inline  bool store(longlong from)
  { return store_longlong((longlong) from, 0); }
  inline  bool store(ulonglong from)
  { return store_longlong((longlong) from, 1); }
  inline bool store(String *str)
  { return store((char*) str->ptr(), str->length(), str->charset()); }

  virtual bool prepare_for_send(List<Item> *item_list) 
  {
    field_count=item_list->elements;
    return 0;
  }
  bool flush()
  { return transport->flush(thd); }
  virtual void end_partial_result_set(THD *thd);
  virtual void prepare_for_resend()=0;

  virtual bool store_null()=0;
  virtual bool store_tiny(longlong from)=0;
  virtual bool store_short(longlong from)=0;
  virtual bool store_long(longlong from)=0;
  virtual bool store_longlong(longlong from, bool unsigned_flag)=0;
  virtual bool store_decimal(const my_decimal *)=0;
  virtual bool store(const char *from, size_t length, CHARSET_INFO *cs)=0;
  virtual bool store(const char *from, size_t length, 
  		     CHARSET_INFO *fromcs, CHARSET_INFO *tocs)=0;
  virtual bool store(float from, uint32 decimals, String *buffer)=0;
  virtual bool store(double from, uint32 decimals, String *buffer)=0;
  virtual bool store(MYSQL_TIME *time)=0;
  virtual bool store_date(MYSQL_TIME *time)=0;
  virtual bool store_time(MYSQL_TIME *time)=0;
  virtual bool store(Field *field)=0;
  virtual int begin_dataset()
  { return transport->begin_dataset(thd); }
  virtual void remove_last_row() {}
  enum enum_protocol_type
  {
    PROTOCOL_TEXT= 0, PROTOCOL_BINARY= 1
    /*
      before adding here or change the values, consider that it is cast to a
      bit in sql_cache.cc.
    */
  };
  virtual enum enum_protocol_type type()= 0;
};


/** Class used for the old (MySQL 4.0 protocol). */

class Protocol_text :public Protocol
{
public:
  Protocol_text(Transport *trans) :Protocol(trans) {}
  virtual void prepare_for_resend();
  virtual bool store_null();
  virtual bool store_tiny(longlong from);
  virtual bool store_short(longlong from);
  virtual bool store_long(longlong from);
  virtual bool store_longlong(longlong from, bool unsigned_flag);
  virtual bool store_decimal(const my_decimal *);
  virtual bool store(const char *from, size_t length, CHARSET_INFO *cs);
  virtual bool store(const char *from, size_t length,
  		     CHARSET_INFO *fromcs, CHARSET_INFO *tocs);
  virtual bool store(MYSQL_TIME *time);
  virtual bool store_date(MYSQL_TIME *time);
  virtual bool store_time(MYSQL_TIME *time);
  virtual bool store(float nr, uint32 decimals, String *buffer);
  virtual bool store(double from, uint32 decimals, String *buffer);
  virtual bool store(Field *field);
  virtual enum enum_protocol_type type() { return PROTOCOL_TEXT; };
};

class Protocol_net_text :public Protocol_text
{
protected:
  Transport_net trans;
public:
  Protocol_net_text() :Protocol_text(&trans), trans(this) {}
  Protocol_net_text(THD *thd_arg) :Protocol_text(&trans), trans(this)
  { init(thd_arg); }
};


class Protocol_binary :public Protocol
{
private:
#ifdef DBUG_OFF
  uint field_pos;
#endif
  uint bit_fields;
public:
  Protocol_binary(Transport *trans) :Protocol(trans) {}
  virtual bool prepare_for_send(List<Item> *item_list);
  virtual void prepare_for_resend();
  virtual bool store_null();
  virtual bool store_tiny(longlong from);
  virtual bool store_short(longlong from);
  virtual bool store_long(longlong from);
  virtual bool store_longlong(longlong from, bool unsigned_flag);
  virtual bool store_decimal(const my_decimal *);
  virtual bool store(const char *from, size_t length, CHARSET_INFO *cs);
  virtual bool store(const char *from, size_t length,
  		     CHARSET_INFO *fromcs, CHARSET_INFO *tocs);
  virtual bool store(MYSQL_TIME *time);
  virtual bool store_date(MYSQL_TIME *time);
  virtual bool store_time(MYSQL_TIME *time);
  virtual bool store(float nr, uint32 decimals, String *buffer);
  virtual bool store(double from, uint32 decimals, String *buffer);
  virtual bool store(Field *field);
  virtual enum enum_protocol_type type() { return PROTOCOL_BINARY; };
};

class Protocol_net_binary :public Protocol_binary
{
protected:
  Transport_net trans;
public:
  Protocol_net_binary() :Protocol_binary(&trans), trans(this) {}
  Protocol_net_binary(THD *thd_arg) :Protocol_binary(&trans), trans(this)
  { init(thd_arg); }
};

#ifdef EMBEDDED_LIBRARY

class Transport_embedded :public Transport
{
protected:
  char **next_field;
  MYSQL_FIELD *next_mysql_field;
  MEM_ROOT *alloc;
  friend class Protocol_emb_text;
public:
  Transport_embedded(Protocol *proto) :Transport(proto) {}
  virtual void send_error_packet(THD *thd, uint sql_errno, const char *err);
  virtual void write_eof_packet(THD *thd, uint server_status, uint total_warn_count);
  virtual bool store_data(THD *thd, const uchar *from, size_t length);
  /*virtual bool store_data(THD *thd, const uchar *from, size_t length,
                          CHARSET_INFO *fromcs, CHARSET_INFO *tocs);*/
  virtual bool write(THD *thd);
  virtual bool send_fields(THD *thd, List<Item> *list, uint flags);
  virtual void send_ok(THD *thd, uint server_status, uint total_warn_count,
                       ha_rows affected_rows, ulonglong id, const char *message);
  virtual void send_eof(THD *thd, uint server_status, uint total_warn_count);
  virtual int begin_dataset(THD *thd);
  virtual bool flush(THD *thd) { return 0; }
};


class Protocol_emb_text :public Protocol_text
{
protected:
  Transport_embedded trans;
public:
  Protocol_emb_text() : Protocol_text(&trans), trans(this) {}
  Protocol_emb_text(THD *thd_arg) : Protocol_text(&trans), trans(this)
  { init(thd_arg); }
  virtual void remove_last_row();
  virtual void prepare_for_resend();
  virtual bool store_null();
};

class Transport_emb_binary :public Transport_embedded
{
public:
  Transport_emb_binary(Protocol *proto) :Transport_embedded(proto) {}
  virtual bool write(THD *thd);
};

class Protocol_emb_binary :public Protocol_binary
{
protected:
  Transport_emb_binary trans;
public:
  Protocol_emb_binary() : Protocol_binary(&trans), trans(this) {}
  Protocol_emb_binary(THD *thd_arg) : Protocol_binary(&trans), trans(this)
  { init(thd_arg); }
};

#endif


void send_warning(THD *thd, uint sql_errno, const char *err=0);
void net_send_error(THD *thd, uint sql_errno=0, const char *err=0);
void net_end_statement(THD *thd);
bool send_old_password_request(THD *thd);
uchar *net_store_data(uchar *to,const uchar *from, size_t length);
uchar *net_store_data(uchar *to,int32 from);
uchar *net_store_data(uchar *to,longlong from);

