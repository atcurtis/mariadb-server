/*
  Copyright (c) 2026 Antony T Curtis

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
  A library with a client library of another maker, for a test: its handles
  look different, so the server must leave its connections alone.
*/

const char *mysql_real_connect(void *mysql, const char *host, const char *user,
                               const char *passwd, const char *db,
                               unsigned int port, const char *unix_socket,
                               unsigned long flags);

const char *mysql_real_connect(void *mysql __attribute__((unused)),
                               const char *host __attribute__((unused)),
                               const char *user __attribute__((unused)),
                               const char *passwd __attribute__((unused)),
                               const char *db __attribute__((unused)),
                               unsigned int port,
                               const char *unix_socket __attribute__((unused)),
                               unsigned long flags)
{
  return port == 42 && flags == 43 ? "connected by the other library" : "bad";
}

const char *other_connect(void);

const char *other_connect(void)
{
  const char *answer= mysql_real_connect(0, 0, 0, 0, 0, 42, 0, 43);
  return answer ? answer : "not connected";
}
