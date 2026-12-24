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
package org.mariadb.psm.maven;

import org.apache.maven.wagon.Wagon;
import org.apache.maven.wagon.providers.http.HttpWagon;
import org.eclipse.aether.transport.wagon.WagonProvider;

/*
  The wagons of a pom's http and https repositories. The distributions
  package the resolver's wagon transport, not its own HTTP one; a file
  repository has a transporter of its own and needs no wagon.
*/
public class HttpWagonProvider implements WagonProvider {
    @Override public Wagon lookup(String roleHint) throws Exception {
        if ("http".equals(roleHint) || "https".equals(roleHint))
            return new HttpWagon();
        throw new IllegalArgumentException("no wagon for " + roleHint);
    }

    @Override public void release(Wagon wagon) {
        /* Nothing is kept */
    }
}
