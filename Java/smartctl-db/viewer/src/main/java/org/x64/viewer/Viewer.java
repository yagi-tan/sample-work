package org.x64.viewer;

import org.apache.commons.csv.CSVFormat;
import org.apache.commons.csv.CSVParser;
import org.apache.commons.csv.CSVRecord;
import org.apache.logging.log4j.Logger;
import org.apache.logging.log4j.LogManager;

import java.io.IOException;
import java.io.UncheckedIOException;
import java.nio.file.Files;
import java.nio.file.FileSystems;
import java.nio.file.Path;
import java.time.format.DateTimeFormatter;
import java.time.format.DateTimeParseException;
import java.time.LocalDateTime;
import java.time.ZoneId;
import java.time.ZonedDateTime;
import java.time.ZoneOffset;
import java.util.stream.Stream;
import java.util.AbstractMap.SimpleImmutableEntry;
import java.util.Arrays;
import java.util.EnumMap;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.SequencedMap;
import java.util.Set;
import java.util.TreeMap;

public class Viewer {
	/** Input data sourced from .csv file(s). */
	final static class InputCsv implements ViewerInput {
		final private List<Path> csvs;
		final private Map<String, Map<ZonedDateTime, SequencedMap<String, Map<ID, String>>>> data;

		public InputCsv(List<Path> csvs) {
			this.csvs = csvs;
			this.data = new HashMap<>();
		}

		@Override
		public Set<String> getDevs() {
			return data.keySet();
		}

		@Override
		public SequencedMap<String, Map<ID, String>> getDevTsData(String dev, ZonedDateTime ts) {
			final Logger log = LogManager.getLogger();

			var dataDev = data.get(dev);
			if (dataDev == null) {
				log.error("Device '{}' not within data.", dev);
				return null;
			}

			var dataDevTs = dataDev.get(ts);
			if (dataDevTs == null) {
				log.error("Timestamp '{}' not within device '{}' data.", ts, dev);
				return null;
			}

			return dataDevTs;
		}

		@Override
		public Set<ZonedDateTime> getDevTss(String dev) {
			final Logger log = LogManager.getLogger();
			var dataDev = data.get(dev);

			if (dataDev == null) {
				log.error("Device '{}' not within data.", dev);
				return null;
			}

			return dataDev.keySet();
		}

		@Override
		public boolean loadData() {
			final Logger log = LogManager.getLogger();
			final CSVFormat fmtCsv = CSVFormat.Builder.create()
				.setAllowMissingColumnNames(false)
				.setDelimiter('|')
				.setCommentMarker(null)
				.setHeader()
				.setIgnoreEmptyLines(true)
				.setIgnoreHeaderCase(true)
				.setIgnoreSurroundingSpaces(true)
				.setQuote('"')
				.setTrim(true)
				.get();
			final DateTimeFormatter fmtTs = DateTimeFormatter.ofPattern("uuuu-MM-dd HH:mm:ss");
			final CSVParser.Builder builder = CSVParser.builder().setFormat(fmtCsv);
			final List<String> colsExp = Arrays.asList("ts (UTC)", "attr", "value", "worst", "raw");
			final ID[] colIds = {ID.VALUE, ID.WORST, ID.RAW};
			boolean result = true;

			for (Path csv : csvs) {
				Map<ZonedDateTime, SequencedMap<String, Map<ID, String>>> dataDev = new TreeMap<>();
				Map.Entry<ZonedDateTime, SequencedMap<String, Map<ID, String>>> tracker = null;

				log.debug("CSV '{}':", csv);

				try (CSVParser parser = builder.setPath(csv).get()) {
					final List<String> colsAct = parser.getHeaderNames();

					if (!colsExp.equals(colsAct)) {
						log.error("CSV columns mismatch for '{}': expect={} actual={}", csv, colsExp,
							colsAct);
						result = false;
						break;
					}

					for (CSVRecord rec : parser) {
						final List<String> row = rec.toList();
						//! @todo Wonder if it's better to just add 'Z' to timestamp to make its zone known.
						final var ts = ZonedDateTime.of(LocalDateTime.parse(row.remove(0), fmtTs),
							ZoneId.ofOffset("", ZoneOffset.UTC));	//remove timestamp
						final String attr = row.remove(0);			//remove attribute name

						//timestamp has changed, accept previous timestamp section
						if ((tracker != null) && !ts.equals(tracker.getKey())) {
							log.trace("\ttimestamp '{}' end", tracker.getKey());
							dataDev.put(tracker.getKey(), tracker.getValue());
							tracker = null;
						}

						if (tracker == null) {						//start new timestamp section
							log.trace("\ttimestamp '{}' start", ts);
							tracker = new SimpleImmutableEntry<>(ts, new TreeMap<>());
						}

						final Map<ID, String> rowData = new EnumMap<>(ID.class);
						for (int idx = 0; idx < row.size(); ++idx) {
							rowData.put(colIds[idx], row.get(idx));
						}
						tracker.getValue().put(attr, rowData);
					}
					if (tracker != null) {							//accept last timestamp section
						log.trace("\ttimestamp '{}' end", tracker.getKey());
						dataDev.put(tracker.getKey(), tracker.getValue());
					}
				}
				catch (IOException e) {
					log.error("Error building CSV parser: {}", e);
					result = false;
				}
				catch (UncheckedIOException e) {
					log.error("Error parsing CSV data from '{}': {}", csv, e);
					result = false;
				}
				catch (DateTimeParseException e) {
					log.error("Error parsing CSV data timestamp from '{}': {}", csv, e);
					result = false;
				}

				if (result) {
					final String devName = csv.getFileName().toString();	//remove '.csv' extension
					data.put(devName.substring(0, devName.length() - 4), dataDev);
				}
				else {
					break;
				}
			}

			return result;
		}
	}

	/**
	 * Parses input folder containing .csv files.
	 * @param pathIn Input folder path.
	 * @return {@link Input} object if there's at least 1 file with {@code .csv} suffix in {@code pathIn}.
	 */
	public static ViewerInput fromCsv(String pathIn) {
		final Logger log = LogManager.getLogger();
		ViewerInput input = null;

		try (Stream<Path> strm = Files.list(FileSystems.getDefault().getPath(pathIn))) {
			final List<Path> csvs = strm.filter(p -> p.toString().endsWith(".csv")).toList();

			if (csvs.isEmpty()) {
				log.error("Error parsing input: No file with '.csv' extension found in '{}'.", pathIn);
			}
			else {
				log.debug(".csv file(s) found:");
				for (var csv : csvs) {
					log.debug("\t{}", csv);
				}

				input = new InputCsv(csvs);
			}
		}
		catch (IOException e) {
			log.error("Error parsing input: {}", e.getMessage());
		}

		return input;
	}
}