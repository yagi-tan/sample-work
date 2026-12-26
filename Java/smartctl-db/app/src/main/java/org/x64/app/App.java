package org.x64.app;

import org.x64.parser.*;
import org.x64.viewer.*;

import org.apache.logging.log4j.Logger;
import org.apache.logging.log4j.LogManager;

import java.time.ZonedDateTime;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

public class App {
	private static final Logger log = LogManager.getLogger();

	private static boolean parse(String pathIn, String pathDb) {
		boolean result;

		try (Db db = new Db(log, pathDb)) {
			//device -> timestamp -> data lines
			final HashMap<String, Map<ZonedDateTime, List<String>>> devs = new HashMap<>();

			Thread t = Thread.ofVirtual().name("Fill DB metadata").start(db);

			result = Parser.parseInput(pathIn, devs);
			try {
				t.join();
			}
			catch (InterruptedException e) {
				log.info("Thread interrupted");
			}

			if (result && db.isOk()) {
				db.saveToDb(devs);
			}
		}

		return result;
	}

	private static boolean view(String pathIn, String pathOds) {
		boolean result = true;

		try (LibreOffice lo = new LibreOffice("localhost", 40012)) {
			Thread t = Thread.ofVirtual().name("View data").start(lo);

			ViewerInput vInput = Viewer.fromCsv(pathIn);
			if ((vInput == null) || !vInput.loadData() || !ViewerInput.reinterpretData(vInput)) {
				result = false;
			}

			try {
				t.join();
				result &= lo.isOk();
			}
			catch (InterruptedException e) {
				log.info("Thread interrupted");
			}

			result &= lo.add(vInput) && lo.save(pathOds);
		}

		return result;
	}

	public static void main(String[] args) {
		if (args.length != 3) {
			log.info("actions:");
			log.info("\tparse <input .txt file> <output SQLite3 .db file>");
			log.info("\tview <input .csv folder> <output .ods file>");
			return;
		}

		switch (args[0]) {
			case "parse" -> parse(args[1], args[2]);
			case "view" -> view(args[1], args[2]);
			default -> log.error("Unsupported action '{}'.", args[0]);
		}
	}
}