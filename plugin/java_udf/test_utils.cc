/* Copyright (C) 2005 MySQL AB

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; either version 2 of the License, or
   (at your option) any later version.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA */

#include "test_utils.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void assert_ints_equal(int actual, int expected, const char *msg) 
{
  if (actual != expected) 
  {
    fprintf(stderr, " %s | actual: %d expected: %d\n", msg, actual, expected);
    exit(1);
  }
}

void assert_ints_not_equal(int actual, int expected, const char *msg) 
{
  if (actual == expected) 
  {
    fprintf(stderr, " %s | actual: %d not expected\n", msg, expected);
    exit(1);
  }
}

void assert_not_NULL(void *ptr, const char *msg) 
{
  if (ptr == NULL) 
  {
    fprintf(stderr, " %s is NULL\n", msg);
    exit(1);
  }
}

void assert_NULL(void *ptr, const char *msg) 
{
  if (ptr != NULL) 
  {
    fprintf(stderr, " %s (0x%08x) is *not* NULL\n", msg, (unsigned)ptr);
    exit(1);
  }
}

void assert_string_equals(const char *left, const char *right, const char *msg)
{
  if (strcmp(left, right))
  {
    fprintf(stderr, "%s: expected <%s> but was <%s>\n", msg, right, left);
    exit(1);
  }
}

void assert_true(int boolean, const char *msg) 
{
  if (boolean == 0) 
    assert_ints_not_equal(boolean, 0, msg);
}

void assert_false(int boolean, const char *msg) 
{
  if (boolean != 0) 
    assert_ints_equal(boolean, 0, msg);
}

void assert_greater_than(int actual, int expected, const char *msg) 
{
  if (actual <= expected) 
  {
    printf(" %s | actual: %d not greater than: %d\n", msg, actual, expected);
    exit(1);
  }
}
