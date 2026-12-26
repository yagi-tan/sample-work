package org.x64.parser;

import org.apache.logging.log4j.Logger;
import org.apache.logging.log4j.LogManager;

import java.io.BufferedReader;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.FileSystems;
import java.nio.file.Path;
import java.time.ZonedDateTime;
import java.time.ZoneOffset;
import java.time.format.DateTimeFormatter;
import java.time.format.DateTimeParseException;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.regex.Pattern;
import java.util.regex.Matcher;

public class Parser {
	/**
	 * Parses input text file containing {@code <disk path>}, {@code time} and {@code smartctl} outputs.
	 * @param pathIn Input text file path.
	 * @param devs Mapper for device -> timestamp -> raw lines.
	 * @return True if input format matches expected data format, and no internal processing error occurred.
	 */
	public static boolean parseInput(String pathIn, Map<String, Map<ZonedDateTime, List<String>>> devs)
	{
		final Logger log = LogManager.getLogger();
		final Pattern ptnData = Pattern.compile("^\\s*(\\d+) (\\S+)\\s+0x[0-9a-f]{4}\\s+(?:(\\d+)\\s+){3}" +
			"(?:(\\S+)\\s+){2}-\\s+(\\S.*)$"), ptnHdd = Pattern.compile("^</dev/disk/by-id/(.+)>.*");
		boolean result = true;

		Path path = FileSystems.getDefault().getPath(pathIn);

		try (BufferedReader reader = Files.newBufferedReader(path, StandardCharsets.UTF_8)) {
			final DateTimeFormatter tsFmt = DateTimeFormatter.ofPattern("EEE LLL ppd hh:mm:ss a zzz yyyy");
			Map<ZonedDateTime, List<String>> hddTss = null;
			List<String> tsLines = null;
			ZonedDateTime tsCur = null;
			String line, hddCur = null;

			while (true) {
				ZonedDateTime tsNew = tsCur;
				String hddNew = hddCur;
				boolean lineProcd = false;

				line = reader.readLine();
				if (line == null) {									//reached EOF
					break;
				}

				if (line.isBlank()) {
					hddNew = null;
					tsNew = null;
					lineProcd = true;
				}

				//only handle data when within hdd/timestamp sections
				if (!lineProcd && (hddNew != null) && (tsNew != null)) {
					Matcher m = ptnData.matcher(line);

					if (m.matches()) {
						if (tsLines == null) {
							log.error("Invalid timestamp line list object for new insertion.");
						}
						else {
							tsLines.add(line);
						}

						lineProcd = true;
					}
				}

				//only handle timestamp when within hdd section
				if (!lineProcd && (hddNew != null)) {
					try {
						tsNew = ZonedDateTime.parse(line, tsFmt).withZoneSameInstant(ZoneOffset.UTC);
						lineProcd = true;
					}
					catch (DateTimeParseException e) {}				//ignored
				}

				if (!lineProcd) {
					Matcher m = ptnHdd.matcher(line);

					if (m.matches()) {
						hddNew = m.group(1);
						lineProcd = true;
					}
				}

				if (tsCur == null ? tsNew != null : !tsCur.equals(tsNew)) {
					log.info("Timestamp '{}' -> '{}'", tsCur, tsNew);

					if (tsNew == null) {
						tsLines = null;
					}
					else {
						tsLines = new ArrayList<>();
						if (hddTss == null) {
							log.error("Invalid HDD timestamp map object for new insertion.");
						}
						else {
							hddTss.put(tsNew, tsLines);
						}
					}

					tsCur = tsNew;
				}
				if (hddCur == null ? hddNew != null : !hddCur.equals(hddNew)) {
					log.info("HDD '{}' -> '{}'", hddCur, hddNew);

					if (hddNew == null) {
						hddTss = null;
					}
					else {
						hddTss = new HashMap<>();
						devs.put(hddNew, hddTss);
					}

					hddCur = hddNew;
				}

				if (!lineProcd) {
					log.error("Invalid input data or out-of-section: {}", line);
					result = false;
					break;
				}
			}
		}
		catch (IllegalArgumentException e) {
			log.error("Invalid timestamp formatter: {}", e.getMessage());
			result = false;
		}
		catch (IOException e) {
			log.error("Error reading input file: {}", e.getMessage());
			result = false;
		}

		return result;
	}
}