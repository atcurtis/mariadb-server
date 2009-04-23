/*
      Copyright (C) 2002-2007 MySQL AB

      This program is free software; you can redistribute it and/or modify
      it under the terms of version 2 of the GNU General Public License as
      published by the Free Software Foundation.

      There are special exceptions to the terms and conditions of the GPL
      as it is applied to this software. View the full text of the
      exception in file EXCEPTIONS-CONNECTOR-J in the directory of this
      software distribution.

      This program is distributed in the hope that it will be useful,
      but WITHOUT ANY WARRANTY; without even the implied warranty of
      MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
      GNU General Public License for more details.

      You should have received a copy of the GNU General Public License
      along with this program; if not, write to the Free Software
      Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA



 */
package com.mysql.udf;

import java.io.IOException;
import java.sql.SQLException;
import java.util.List;
import java.util.Properties;

import com.mysql.jdbc.Buffer;
import com.mysql.jdbc.ConnectionImpl;
import com.mysql.jdbc.Field;
import com.mysql.jdbc.MysqlIO;
import com.mysql.jdbc.ResultSetImpl;
import com.mysql.jdbc.ResultSetInternalMethods;
import com.mysql.jdbc.ResultSetRow;
import com.mysql.jdbc.RowData;
import com.mysql.jdbc.StatementImpl;


/**
 * This class is used by Connection for communicating with the MySQL server by
 * wrapping the mysqllib.
 *
 */
public class MysqlIOtype2 implements MysqlIO {
    /**
     * Constructor:  Connect to the MySQL server and setup a stream connection.
     *
     * @param props the Properties from DriverManager.getConnection()
     * @param conn the Connection that is creating us
     *
     * @throws IOException if an IOException occurs during connect.
     * @throws SQLException if a database access error occurs.
     */
    public MysqlIOtype2(Properties props, ConnectionImpl conn)
            throws IOException, SQLException {
    }

    public void changeUser(String userName, String password, String database)
            throws SQLException {
    }

    public void checkForCharsetMismatch() {
    }

    public void clearInputStream() throws SQLException {
    }

    public void closeStreamer(RowData streamer) throws SQLException {
    }

    public void disableMultiQueries() throws SQLException {
    }

    public void doHandshake(String user, String password, String database)
            throws SQLException {
    }

    public void enableMultiQueries() throws SQLException {
    }

    public List fetchRowsViaCursor(List fetchedRows, long statementId,
            Field[] columnTypes, int fetchSize, boolean useBufferRowExplicit)
            throws SQLException {
        return null;
    }

    public void forceClose() {
    }

    public int getCommandCount() {
        return 0;
    }

    public String getHost() {
        return null;
    }

    public long getLastPacketSentTimeMs() {
        return 0;
    }

    public int getServerMajorVersion() {
        return 0;
    }

    public int getServerMinorVersion() {
        return 0;
    }

    public int getServerStatus() {
        return 0;
    }

    public int getServerSubMinorVersion() {
        return 0;
    }

    public String getServerVersion() {
        return null;
    }

    public Buffer getSharedSendPacket() {
        return null;
    }

    public long getThreadId() {
        return 0;
    }

    public boolean hasLongColumnInfo() {
        return false;
    }

    public boolean inTransactionOnServer() {
        return false;
    }

    public void initializeStatementInterceptors(String interceptorClasses,
            Properties props) throws SQLException {
    }

    public boolean isDataAvailable() throws SQLException {
        return false;
    }

    public boolean isSetNeededForAutoCommitMode(boolean autoCommitFlag) {
        return false;
    }

    public ResultSetRow nextRow(Field[] fields, int columnCount,
            boolean isBinaryEncoded, int resultSetConcurrency,
            boolean useBufferRowIfPossible, boolean useBufferRowExplicit,
            boolean canReuseRowPacketForBufferRow, Buffer existingRowPacket)
            throws SQLException {
        return null;
    }

    public void quit() throws SQLException {
    }

    public ResultSetImpl readAllResults(StatementImpl callingStatement,
            int maxRows, int resultSetType, int resultSetConcurrency,
            boolean streamResults, String catalog, Buffer resultPacket,
            boolean isBinaryEncoded, long preSentColumnCount,
            Field[] metadataFromCache) throws SQLException {
        return null;
    }

    public void resetMaxBuf() {
    }

    public Buffer sendCommand(int command, String extraData,
            Buffer queryPacket, boolean skipCheck, String extraDataCharEncoding)
            throws SQLException {
        return null;
    }

    public int serverCharsetIndex() {
        return 0;
    }

    public void setServerCharsetIndex(int serverCharsetIndex) {
    }

    public ResultSetInternalMethods sqlQueryDirect(
            StatementImpl callingStatement, String query,
            String characterEncoding, Buffer queryPacket, int maxRows,
            int resultSetType, int resultSetConcurrency, boolean streamResults,
            String catalog, Field[] cachedMetadata) throws Exception {
        return null;
    }

    public boolean tackOnMoreStreamingResults(ResultSetImpl addingTo)
            throws SQLException {
        return false;
    }

    public boolean versionMeetsMinimum(int major, int minor, int subminor) {
        return false;
    }

    public long getLastPacketReceivedTimeMs() {
        return 0;
    }

    public Buffer sendCommand(int command, String extraData,
        Buffer queryPacket, boolean skipCheck, String extraDataCharEncoding,
        int timeoutMillis) throws SQLException {
        return null;
    }

    public void setStatementInterceptors(List statementInterceptors) {
    }

}
