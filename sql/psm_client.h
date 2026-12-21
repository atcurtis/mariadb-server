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

#ifndef PSM_CLIENT_INCLUDED
#define PSM_CLIENT_INCLUDED

/*
  Between psm_client.cc, which is compiled with the headers of the client
  library, and the server. So there are only plain types in here.
*/

struct Psm_client_info
{
  const char *server_version;
  const char *db;
  unsigned long thread_id;
  unsigned int server_status;
};

/* A routine runs on this thread */
bool psm_client_in_routine();
/* The other functions are for this routine. See plugin_psm.h for the results */
int psm_client_open(unsigned long long client_flags, unsigned int collation,
                    unsigned long long *sql, Psm_client_info *info);
int psm_client_command(unsigned long long sql, const unsigned char *packet,
                       size_t length, const unsigned char **reply,
                       size_t *reply_length);
void psm_client_close(unsigned long long sql);
/* Does not return if the language can prevent that the connection is closed */
void psm_client_in_use();

#endif /* PSM_CLIENT_INCLUDED */
