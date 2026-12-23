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
package org.mariadb.psm.library;

import java.nio.file.Path;
import java.util.List;

/*
  What makes a pom library's jars: java_udf_maven.jar has the one on the
  distribution's Maven Resolver, which java_udf.jar doesn't need otherwise
*/
public interface PomResolver {
    /*
      The jars of the pom's compile and runtime dependencies, in class path
      order. Only the pom's own repositories are asked; what they give is
      kept in localRepository. readOnlyRepositories are directories in the
      Maven layout which are looked in first and never written.
    */
    List<Path> resolve(String pom, Path localRepository,
                       List<Path> readOnlyRepositories)
            throws LibraryException;
}
