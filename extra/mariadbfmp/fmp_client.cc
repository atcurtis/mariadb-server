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
  The backends of sql/psm_client.cc in mariadbfmp: the client library which
  a routine links against talks to the server through the call, as in the
  server it talks through the session's thread.
*/

#include "fmp.h"
#include "psm_client.h"

bool psm_client_in_routine()
{
  return fmp_call && !fmp_in_command(fmp_call);
}

int psm_client_open(unsigned long long client_flags, unsigned int collation,
                    unsigned long long *sql, Psm_client_info *info)
{
  uint64 id;
  int rc= fmp_sql_open(fmp_call, true, client_flags, collation, &id);
  if (!rc)
  {
    Fmp_session *session= fmp_call_session(fmp_call);
    *sql= id;
    info->server_version= session->server_version.c_str();
    info->db= session->no_db ? NULL : session->db.c_str();
    info->thread_id= (unsigned long) session->thread_id;
    info->server_status= session->server_status;
  }
  return rc;
}

int psm_client_command(unsigned long long sql, const unsigned char *packet,
                       size_t length, const unsigned char **reply,
                       size_t *reply_length)
{
  return fmp_sql_command(fmp_call, sql, packet, length, reply, reply_length);
}

void psm_client_close(unsigned long long sql)
{
  fmp_sql_close(fmp_call, sql);
}

void psm_client_in_use()
{
  if (fmp_call)
    fmp_sql_hook(fmp_call_session(fmp_call), MYSQL_PSM_SQL_IN_USE);
}
