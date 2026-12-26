package org.x64.viewer;

import java.time.ZonedDateTime;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.EnumMap;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import java.util.regex.PatternSyntaxException;
import java.util.SequencedMap;
import java.util.Set;

public sealed interface ViewerInput permits Viewer.InputCsv {
	static enum ID {
		VALUE("value"),
		WORST("worst"),
		RAW("raw"),
		RAW_AVG("raw_avg"),
		RAW_CUR("raw_current"),
		RAW_MAX("raw_max"),
		RAW_MIN("raw_min"),
		RAW_UNKNOWN("raw_unknown");

		//ensure array to be in ascending order for as binary search input
		private static final ID[] PrimaryIds = new ID[]{VALUE, WORST, RAW};
		private static final Map<ID, ID[]> SecondaryMapping = new EnumMap<>(ID.class);

		public final String label;

		static {
			SecondaryMapping.put(RAW, new ID[]{RAW_AVG, RAW_CUR, RAW_MAX, RAW_MIN, RAW_UNKNOWN});
		}

		ID(String label) {
			this.label = label;
		}

		/**
		 * Lists down primary IDs (those coming directly from input source, not modified for viewing).
		 * @return Array of {@link ID}s. Do not modify.
		 */
		public static ID[] getPrimaryIds() {
			return PrimaryIds;
		}

		/**
		 * Maps primary ID to its secondary ID(s), if any. To signal a primary ID doesn't have secondary ID,
		 * that ID is to be missing from mapping.
		 * @return Map of {@link ID} to its secondary {@link ID}(s). Do not modify.
		 */
		public static Map<ID, ID[]> getSecondaryMapping() {
			return SecondaryMapping;
		}

		/**
		 * Checks if {@code id} is primary ID.
		 * @param id Target ID.
		 * @return True if {@code id} is primary ID.
		 */
		public static boolean isPrimaryId(ID id) {
			return (Arrays.binarySearch(PrimaryIds, id) >= 0);
		}
	};

	/**
	 * Reinterprets some columns' data (e.g. vendor specific) that're not directly usable for viewing by
	 * adding secondary ID as new column(s) for specific/known attribute/data pattern.
	 * @param vInput Data after calling {@link loadData}.
	 * @return True if no error has occurred.
	 */
	static boolean reinterpretData(ViewerInput vInput) {
		//helper object to contain function and associated data
		abstract class ProcFx {
			final protected Pattern ptn;

			public ProcFx(String ptn) throws PatternSyntaxException {
				this.ptn = Pattern.compile(ptn);
			}

			public abstract void proc(Map<ID, String> cols);
		}

		final Map<String, ProcFx[]> mapMain = new HashMap<>();
		List<ProcFx> ptns;
		boolean result = true;

		//setup data reinterpretation mapping. pattern array item ordering is important.
		//******************************************************************************
		ptns = new ArrayList<>();
		ptns.add(new ProcFx("^(\\d+)/(\\d+)$") {
			@Override
			public void proc(Map<ID, String> cols) {
				final String data = cols.get(ID.RAW);

				if (data != null) {
					Matcher m = ptn.matcher(data);

					if (m.matches() && (m.groupCount() == 2)) {
						//! @todo Don't know meaning of this data yet.
						cols.put(ID.RAW_UNKNOWN, "0");
					}
				}
			}
		});
		mapMain.put("170 - Bad_Blk_Ct_Lat/Erl", ptns.toArray(ProcFx[]::new));

		ptns = new ArrayList<>();
		ptns.add(new ProcFx("^(\\d+) \\(Average (\\d+)\\)$") {
			@Override
			public void proc(Map<ID, String> cols) {
				final String data = cols.get(ID.RAW);

				if (data != null) {
					Matcher m = ptn.matcher(data);

					if (m.matches() && (m.groupCount() == 2)) {
						cols.put(ID.RAW_MAX, m.group(1));
						cols.put(ID.RAW_AVG, m.group(2));
					}
				}
			}
		});
		mapMain.put("173 - MaxAvgErase_Ct", ptns.toArray(ProcFx[]::new));

		ptns = new ArrayList<>();
		ptns.add(new ProcFx("^(\\d+ ?){3}$") {
			@Override
			public void proc(Map<ID, String> cols) {
				final String data = cols.get(ID.RAW);

				if (data != null) {
					Matcher m = ptn.matcher(data);

					if (m.matches() && (m.groupCount() == 3)) {
						//! @todo Don't know meaning of this data yet.
						cols.put(ID.RAW_UNKNOWN, "0");
					}
				}
			}
		});
		mapMain.put("188 - Command_Timeout", ptns.toArray(ProcFx[]::new));

		ptns = new ArrayList<>();
		ptns.add(new ProcFx("^(\\d+) \\(Min/Max (\\d+)/(\\d+)\\)$") {
			@Override
			public void proc(Map<ID, String> cols) {
				final String data = cols.get(ID.RAW);

				if (data != null) {
					Matcher m = ptn.matcher(data);

					if (m.matches() && (m.groupCount() == 3)) {
						cols.put(ID.RAW_CUR, m.group(1));
						cols.put(ID.RAW_MIN, m.group(2));
						cols.put(ID.RAW_MAX, m.group(3));
					}
				}
			}
		});
		mapMain.put("190 - Airflow_Temperature_Cel", ptns.toArray(ProcFx[]::new));

		ptns = new ArrayList<>();
		ptns.add(new ProcFx("^(\\d+) \\(Min/Max (\\d+)/(\\d+)\\)$") {
			@Override
			public void proc(Map<ID, String> cols) {
				final String data = cols.get(ID.RAW);

				if (data != null) {
					Matcher m = ptn.matcher(data);

					if (m.matches() && (m.groupCount() == 3)) {
						cols.put(ID.RAW_CUR, m.group(1));
						cols.put(ID.RAW_MIN, m.group(2));
						cols.put(ID.RAW_MAX, m.group(3));
					}
				}
			}
		});
		ptns.add(new ProcFx("^(\\d+) \\((\\d+ ?){5}\\)$") {
			@Override
			public void proc(Map<ID, String> cols) {
				final String data = cols.get(ID.RAW);

				if (data != null) {
					Matcher m = ptn.matcher(data);

					if (m.matches() && (m.groupCount() == 6)) {
						//! @todo Don't know meaning for the rest of this data yet.
						cols.put(ID.RAW_CUR, m.group(1));
					}
				}
			}
		});
		mapMain.put("194 - Temperature_Celsius", ptns.toArray(ProcFx[]::new));

		ptns = new ArrayList<>();
		ptns.add(new ProcFx("^(\\d+)h\\+(\\d+)m\\+(\\d{2}\\.\\d{3})s$") {
			@Override
			public void proc(Map<ID, String> cols) {
				final String data = cols.get(ID.RAW);

				if (data != null) {
					Matcher m = ptn.matcher(data);

					if (m.matches() && (m.groupCount() == 3)) {
						//convert to seconds
						cols.put(ID.RAW_CUR, Float.toString(Integer.parseInt(m.group(1)) * 3600
							+ Integer.parseInt(m.group(2)) * 60 + Float.parseFloat(m.group(3))));
					}
				}
			}
		});
		mapMain.put("240 - Head_Flying_Hours", ptns.toArray(ProcFx[]::new));
		//******************************************************************************

		for (String devName : vInput.getDevs()) {
			for (ZonedDateTime ts : vInput.getDevTss(devName)) {
				for (Map.Entry<String, Map<ID, String>> entry : vInput.getDevTsData(devName, ts).entrySet()) {
					final ProcFx[] procs = mapMain.get(entry.getKey());

					if (procs != null) {
						final var cols = entry.getValue();
						for (var proc : procs) {
							proc.proc(cols);
						}
					}
				}
			}
		}

		return result;
	}

	Set<String> getDevs();
	SequencedMap<String, Map<ID, String>> getDevTsData(String dev, ZonedDateTime ts);
	Set<ZonedDateTime> getDevTss(String dev);

	/**
	 * Loads data from input source into internal representation.
	 * @return True if input source has expected data and format.
	 */
	boolean loadData();
}