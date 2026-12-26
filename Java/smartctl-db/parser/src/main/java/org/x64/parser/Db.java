package org.x64.parser;

import org.apache.logging.log4j.Logger;

import java.io.Closeable;
import java.sql.Connection;
import java.sql.DriverManager;
import java.sql.PreparedStatement;
import java.sql.ResultSet;
import java.sql.SQLException;
import java.sql.Statement;
import java.time.ZonedDateTime;
import java.util.Collection;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.regex.Pattern;

public class Db implements Closeable, Runnable {
	private static final String TABLE_ATTRIBS = "attribs";
	private static final String TABLE_TYPES = "types";
	private static final String TABLE_UPDATES  = "updates";

	private final Map<Integer, Set<String>> attribs = new HashMap<>();
	private final Map<String, Integer> types = new HashMap<>();
	private final Map<String, Integer> updates = new HashMap<>();

	private boolean filled = false, hasError = false;
	private Connection dbConn = null;
	private Logger log = null;
	private String pathDb = null;

	public Db(Logger log, String pathDb) {
		this.log = log;
		this.pathDb = pathDb;
	}

	@Override
	public void close() {
		if (dbConn != null) {
			try {
				dbConn.close();
				dbConn = null;
			}
			catch (SQLException e) {
				log.error("DB error: {}", pathDb, e.getMessage());
			}
		}
	}

	@Override
	public void run() {
		hasError = false;

		try {
			if (dbConn == null) {
				dbConn = DriverManager.getConnection("jdbc:sqlite:" + pathDb);
			}

			if (!filled) {
				prepareDb();
				filled = true;
			}
		}
		catch (SQLException e) {
			log.error("DB error: {}", pathDb, e.getMessage());
			hasError = true;
		}
	}

	/**
	 * Helper function to retrieve metadata, and do database insert if not exists.
	 * @param <K> Metadata map key, type depends on metadata type. Must be either 'Integer' or 'String', and
	 *			  different from {@code <V>}.
	 * @param <V> Metadata map value, type depends on metadata type. Must be either 'Integer' or 'String', and
	 *			  different from {@code <K>}.
	 * @param stmt JDBC statement object for DB insert/update.
	 * @param table DB table name for this metadata type.
	 * @param key Metadata map key.
	 * @param val Metadata map value.
	 * @return Metadata row index if found/valid, or -1 if error has occurred.
	 */
	private <K, V, E> int getMetadata(Statement stmt, String table, Map<K, V> meta, K key, E val)
	throws SQLException {
		String col = null;
		Integer row;

		if ((key instanceof Integer) && (val instanceof String)) {
			row = (Integer) key;

			if (meta.containsKey(key)) {
				final Set<String> metaVal = (Set<String>) meta.get(key);

				if (metaVal.add((String) val)) {					//entry set missing this value
					col = String.join(",", metaVal);
				}
			}
			else {													//entry not found
				col = (String) val;
				final Set<String> metaVal = new HashSet<>(4);
				metaVal.add(col);
				meta.put(key, (V) metaVal);
			}
		}
		else if ((key instanceof String) && (val instanceof Integer)) {
			row = (Integer) meta.getOrDefault(key, null);

			if (row == null) {										//entry not found
				final Collection<Integer> keys = (Collection<Integer>) meta.values();

				//we can use "INSERT..RETURNING" with AUTOINCREMENTed table, but too lazy to handle that
				for (int i = 0; i < Integer.MAX_VALUE; ++i) {
					if (!keys.contains(i)) {
						row = i;
						break;
					}
				}

				col = (String) key;
				meta.put(key, (V) row);
			}
		}
		else {
			log.error("Unsupported map key/value type '{}->{}'.", key, val);
			row = -1;
		}

		if (col != null) {
			//definitely can cause SQL injection, but too lazy to use prepared statement
			stmt.executeUpdate(String.format("INSERT OR REPLACE INTO %s VALUES(%d,'%s')", table, row, col));
		}

		return row;
	}

	/**
	 * Setup DB for metadata tables and retrieves data for mappings.
	 * @return True if no error has occurred.
	 */
	private boolean prepareDb() {
		ResultSet rset;
		String sql;
		boolean result = true;

		try (Statement stmt = dbConn.createStatement()) {
			sql = String.format("CREATE TABLE IF NOT EXISTS %s(id INTEGER PRIMARY KEY ASC, name TEXT) STRICT",
				TABLE_ATTRIBS);
			stmt.execute(sql);
			sql = String.format("SELECT id,name FROM %s", TABLE_ATTRIBS);
			rset = stmt.executeQuery(sql);
			for (int i = 0; rset.next(); ++i) {
				final String[] names = rset.getString("name").split(",");
				final Set<String> val = new HashSet<>(4);

				for (int j = 0; j < names.length; ++j) {
					val.add(names[j]);
				}
				attribs.put(rset.getInt("id"), val);
			}

			sql = String.format("CREATE TABLE IF NOT EXISTS %s(id INTEGER PRIMARY KEY ASC, name TEXT " +
				"UNIQUE) STRICT", TABLE_TYPES);
			stmt.execute(sql);
			sql = String.format("SELECT id,name FROM %s", TABLE_TYPES);
			rset = stmt.executeQuery(sql);
			for (int i = 0; rset.next(); ++i) {
				types.put(rset.getString("name"), rset.getInt("id"));
			}

			sql = String.format("CREATE TABLE IF NOT EXISTS %s(id INTEGER PRIMARY KEY ASC, name TEXT " +
				"UNIQUE) STRICT", TABLE_UPDATES);
			stmt.execute(sql);
			sql = String.format("SELECT id,name FROM updates", TABLE_UPDATES);
			rset = stmt.executeQuery(sql);
			for (int i = 0; rset.next(); ++i) {
				updates.put(rset.getString("name"), rset.getInt("id"));
			}
		}
		catch (SQLException e) {
			log.error("DB prep error: {}", e.getMessage());
			result = false;
		}

		return result;
	}

	/**
	 * Processes single {@code smartctl} entry for single device.
	 * @param stmt JDBC statement object for DB metadata insert/update.
	 * @param pstmt JDBC prepared statement object for DB device SMART insert.
	 * @param entry {@code smartctl} single output line.
	 * @param split {@code entry} parameter splitter into data columns.
	 */
	private boolean procEntry(Statement stmt, PreparedStatement pstmt, String entry, Pattern split)
	throws SQLException {
		final String[] cols = split.split(entry.strip(), 10);

		if (cols.length != 10) {
			log.error("Entry '{}' split error (result='{}')", entry, cols);
			return false;
		}

		try {
			int data;

			data = getMetadata(stmt, TABLE_ATTRIBS, attribs, Integer.valueOf(cols[0]), cols[1]);
			if (data == -1) {
				return false;
			}
			else {
				pstmt.setInt(2, data);
			}

			pstmt.setInt(3, Integer.decode(cols[2]));
			pstmt.setInt(4, Integer.parseUnsignedInt(cols[3]));
			pstmt.setInt(5, Integer.parseUnsignedInt(cols[4]));
			pstmt.setInt(6, Integer.parseUnsignedInt(cols[5]));

			data = getMetadata(stmt, TABLE_TYPES, types, cols[6], -1);
			if (data == -1) {
				return false;
			}
			else {
				pstmt.setInt(7, data);
			}

			data = getMetadata(stmt, TABLE_UPDATES, updates, cols[7], -1);
			if (data == -1) {
				return false;
			}
			else {
				pstmt.setInt(8, data);
			}

			pstmt.setString(9, cols[8]);
			pstmt.setString(10, cols[9]);
		}
		catch (NumberFormatException e) {
			log.error("Invalid entry '{}': {}", entry, e);
			return false;
		}

		pstmt.executeUpdate();

		return true;
	}

	public boolean isOk() {
		return !hasError;
	}

	/**
	 * Saves {@code smartctl} output data to database.
	 * @param devs Mapper for device -> timestamp -> raw lines.
	 * @return True if no error has occurred.
	 */
	public boolean saveToDb(Map<String, Map<ZonedDateTime, List<String>>> devs) {
		final Pattern ptnSplit = Pattern.compile("\s+");
		String sql;
		boolean result = true;

		try (Statement stmt = dbConn.createStatement()) {
			for (Map.Entry<String, Map<ZonedDateTime, List<String>>> dev : devs.entrySet()) {
				final String devName = dev.getKey();
				log.info("devName:{}", devName);

				sql = String.format("CREATE TABLE IF NOT EXISTS '%s'(ts REAL,attr INTEGER,flag INTEGER," +
					"value INTEGER,worst INTEGER,thresh INTEGER,type INTEGER,updated INTEGER,fail TEXT,raw " +
					"TEXT,PRIMARY KEY(ts, attr),FOREIGN KEY(attr) REFERENCES %s,FOREIGN KEY(type) " +
					"REFERENCES %s,FOREIGN KEY(updated) REFERENCES %s) STRICT, WITHOUT ROWID", devName,
					TABLE_ATTRIBS, TABLE_TYPES, TABLE_UPDATES);
				stmt.executeUpdate(sql);

				sql = String.format("INSERT OR IGNORE INTO '%s' VALUES(julianday(?),?,?,?,?,?,?,?,?,?)",
					devName);
				try (PreparedStatement pstmt = dbConn.prepareStatement(sql)) {
					for (Map.Entry<ZonedDateTime, List<String>> ts : dev.getValue().entrySet()) {
						final String tsStr = ts.getKey().toString();
						log.info("\ttimestamp:{}", tsStr);

						pstmt.setString(1, tsStr);
						for (String entry : ts.getValue()) {
							if (!procEntry(stmt, pstmt, entry, ptnSplit)) {
								result = false;
								break;
							}
						}

						if (!result) {
							break;
						}
					}
				}

				if (!result) {
					break;
				}
			}
		}
		catch (SQLException e) {
			log.error("DB save error: {}", e.getMessage());
			result = false;
		}

		return result;
	}
}