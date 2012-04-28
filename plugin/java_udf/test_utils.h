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

#ifndef _TEST_UTILS_H_
#define _TEST_UTILS_H_

void assert_ints_equal(int actual, int expected, const char *msg);

void assert_ints_not_equal(int actual, int expected, const char *msg);

void assert_not_NULL(void *ptr, const char *msg);

void assert_NULL(void *ptr, const char *msg);

void assert_string_equals(const char *left, const char *right, const char *msg);

void assert_true(int boolean, const char *msg);

void assert_false(int boolean, const char *msg);

void assert_greater_than(int actual, int expected, const char *msg);

#endif /*_TEST_UTILS_H_*/
