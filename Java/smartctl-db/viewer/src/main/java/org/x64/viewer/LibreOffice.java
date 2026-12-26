package org.x64.viewer;

import com.sun.star.awt.Rectangle;
import com.sun.star.beans.PropertyValue;
import com.sun.star.beans.XPropertySet;
import com.sun.star.bridge.XUnoUrlResolver;
import com.sun.star.chart.XChartDocument;
import com.sun.star.chart.XDiagram;
import com.sun.star.comp.helper.Bootstrap;
import com.sun.star.connection.ConnectionSetupException;
import com.sun.star.connection.NoConnectException;
import com.sun.star.container.XIndexAccess;
import com.sun.star.document.XEmbeddedObjectSupplier;
import com.sun.star.frame.XDesktop2;
import com.sun.star.frame.XStorable;
import com.sun.star.lang.IllegalArgumentException;
import com.sun.star.lang.Locale;
import com.sun.star.lang.XMultiServiceFactory;
import com.sun.star.lang.WrappedTargetException;
import com.sun.star.lang.XComponent;
import com.sun.star.sheet.XSpreadsheetDocument;
import com.sun.star.sheet.XSpreadsheet;
import com.sun.star.sheet.XSpreadsheets;
import com.sun.star.sheet.XUsedAreaCursor;
import com.sun.star.table.CellRangeAddress;
import com.sun.star.table.XCellCursor;
import com.sun.star.table.XCellRange;
import com.sun.star.table.XColumnRowRange;
import com.sun.star.table.XTableChart;
import com.sun.star.table.XTableCharts;
import com.sun.star.table.XTableChartsSupplier;
import com.sun.star.uno.UnoRuntime;
import com.sun.star.uno.XComponentContext;
import com.sun.star.util.NumberFormat;
import com.sun.star.util.XMergeable;
import com.sun.star.util.XNumberFormats;
import com.sun.star.util.XNumberFormatsSupplier;

import org.apache.logging.log4j.Logger;
import org.apache.logging.log4j.LogManager;

import java.io.Closeable;
import java.time.format.DateTimeFormatter;
import java.time.ZonedDateTime;
import java.util.AbstractMap;
import java.util.ArrayList;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.SequencedMap;
import java.util.SequencedSet;
import java.util.Set;

public class LibreOffice implements Closeable, Runnable {
	//all chart dimensions are in 10um
	private static final int CHART_GAP = 200, CHART_HEIGHT = 6000, CHART_WIDTH = 50000;

	private boolean hasError = false;

	private String host = null;
	private int port = -1, tsFormatKey = -1;

	private XDesktop2 desktop = null;
	private XComponent doc = null;
	private XSpreadsheets sheets = null;

	/**
	 * Constructor.
	 * @param host LibreOffice instance host (usually 'localhost').
	 * @param port LibreOffice instance socket port.
	 */
	public LibreOffice(String host, int port) {
		this.host = host;
		this.port = port;
	}

	@Override
	public void close() {
		final Logger log = LogManager.getLogger();

		if (doc != null) {
			try {
				doc.dispose();
			}
			catch (Exception e) {
				log.error("Error closing LibreOffice document object: {}", e);
			}
			finally {
				doc = null;
			}
		}

		if (desktop != null) {
			try {
				desktop.terminate();
			}
			catch (Exception e) {
				log.error("Error closing LibreOffice desktop object: {}", e);
			}
			finally {
				desktop = null;
			}
		}
	}

	@Override
	public void run() {
		final Logger log = LogManager.getLogger();
		//lower->higher index = higher->lower priority
		final String[] TsFormats = {"YYYY-MM-DD\"T\"HH:MM:SS", "YYYY-MM-DD\"T\"HH:MM:SS.000"};

		try {
			XComponentContext ctxL = Bootstrap.createInitialComponentContext(null);
			XUnoUrlResolver resolver = UnoRuntime.queryInterface(XUnoUrlResolver.class,
				ctxL.getServiceManager().createInstanceWithContext("com.sun.star.bridge.UnoUrlResolver",
				ctxL));

			XComponentContext ctx = UnoRuntime.queryInterface(XComponentContext.class, resolver.resolve(
				String.format("uno:socket,host=%s,port=%d;urp;StarOffice.ComponentContext", host, port)));
			desktop = UnoRuntime.queryInterface(XDesktop2.class,
				ctx.getServiceManager().createInstanceWithContext("com.sun.star.frame.Desktop", ctx));

			doc = desktop.loadComponentFromURL("private:factory/scalc", "_blank", 0, new PropertyValue[0]);
			sheets = UnoRuntime.queryInterface(XSpreadsheetDocument.class, doc).getSheets();

			final XNumberFormats fmts = UnoRuntime.queryInterface(XNumberFormatsSupplier.class, doc)
				.getNumberFormats();
			int tsLastIdx = Integer.MAX_VALUE;
			for (int key : fmts.queryKeys(NumberFormat.DATETIME, new Locale(), false)) {
				final String fmt = (String) fmts.getByKey(key).getPropertyValue("FormatString");

				for (int idx = 0; idx < TsFormats.length; ++idx) {
					if (fmt.equals(TsFormats[idx]) && (tsLastIdx > idx)) {
						tsFormatKey = key;
						tsLastIdx = idx;
					}
				}
			}
			if (tsFormatKey == -1) {
				log.error("Target ISO 8601 for timestamp format not found within known number formats.");
				hasError = true;
			}
		}
		catch (NoConnectException | ConnectionSetupException | IllegalArgumentException e) {
			log.error("Error connecting to LibreOffice instance: {}", e);
			hasError = true;
		}
		catch (Exception e) {
			log.error("Error initialising LibreOffice context: {}", e);
			hasError = true;
		}
	}

	public boolean isOk() {
		return !hasError;
	}

	/**
	 * Adds new sheet for incoming device data to spreadsheet.
	 * @param vInput Data to be put into spreadsheet. Must not be null.
	 * @return True if no error has occurred.
	 */
	public boolean add(ViewerInput vInput) {
		final Logger log = LogManager.getLogger();
		final XIndexAccess iacc = UnoRuntime.queryInterface(XIndexAccess.class, sheets);
		short sheetIdx = (short) iacc.getCount();
		boolean result = true;

		for (String devName : vInput.getDevs()) {
			SequencedSet<Map.Entry<String, ViewerInput.ID>> cols = null;
			XPropertySet props;
			int curRow = 2;											//skip header rows

			try {
				sheets.insertNewByName(devName, sheetIdx);
				XSpreadsheet sheet = UnoRuntime.queryInterface(XSpreadsheet.class, iacc.getByIndex(sheetIdx));

				log.debug("Device '{}' at sheet {}", devName, sheetIdx);

				for (ZonedDateTime ts : vInput.getDevTss(devName)) {
					log.debug("\tts={}", ts);

					SequencedMap<String, Map<ViewerInput.ID, String>> tsData =
						vInput.getDevTsData(devName, ts);

					if (cols == null) {
						cols = addHeader(log, sheet, tsData);
						result = (cols != null) && !cols.isEmpty();
					}

					if (!result || !addData(log, sheet, ts, cols, tsData, curRow)) {
						result = false;
						break;
					}

					curRow += 1;
				}

				//set timestamp column cells formatting to datetime before creating chart to avoid needing to
				//set x-axis formatting manually
				props = UnoRuntime.queryInterface(XPropertySet.class,
					sheet.getCellRangeByPosition(0, 2, 0, curRow - 1));
				props.setPropertyValue("NumberFormat", tsFormatKey);

				//ensure all columns always fully show contained value
				if (result && (cols != null)) {
					for (int idx = 0; idx < cols.size(); ++idx) {
						props = UnoRuntime.queryInterface(XPropertySet.class,
							UnoRuntime.queryInterface(XIndexAccess.class,
								UnoRuntime.queryInterface(XColumnRowRange.class,
									sheet).getColumns()).getByIndex(idx));
						props.setPropertyValue("OptimalWidth", true);
					}
				}

				result &= addChart(log, sheet, sheetIdx, cols, curRow - 1);
			}
			catch (com.sun.star.lang.IndexOutOfBoundsException | WrappedTargetException e) {
				log.error("Error accessing sheet for device '{}' in spreadsheet: {}", devName, e);
				result = false;
			}
			catch (com.sun.star.beans.UnknownPropertyException | com.sun.star.beans.PropertyVetoException e) {
				log.error("Error setting column props for device '{}' in spreadsheet: {}", devName, e);
				result = false;
			}

			if (!result) {
				break;
			}

			++sheetIdx;
		}

		return result;
	}

	/**
	 * Saves (possibly modified with new data) spreadsheet document to file.
	 * @param pathOds Target file as save destination.
	 * @return True if no error has occurred.
	 */
	public boolean save(String pathOds) {
		final Logger log = LogManager.getLogger();
		boolean result = true;

		PropertyValue[] pvs = new PropertyValue[1];
		pvs[0] = new PropertyValue();
		pvs[0].Name = "FilterName";
		pvs[0].Value = "calc8";

		try {
			sheets.removeByName("Sheet1");							//remove unused default sheet

			//path must be in URL format
			UnoRuntime.queryInterface(XStorable.class, doc).storeToURL(String.format("file://%s", pathOds),
				pvs);
		}
		catch (com.sun.star.container.NoSuchElementException | com.sun.star.lang.WrappedTargetException e) {
			log.error("Error removing default sheet when saving spreadsheet: {}", e);
			result = false;
		}
		catch (com.sun.star.io.IOException e) {
			log.error("Error saving spreadsheet to '{}': {}", pathOds, e);
			result = false;
		}

		return result;
	}

	private boolean addChart(Logger log, XSpreadsheet sheet, short sheetIdx,
	SequencedSet<Map.Entry<String, ViewerInput.ID>> cols, int dataLastRow) {
		ArrayList<Integer> attrCol = new ArrayList<>();
		String curAttr = null;
		int curCol = 1;
		boolean lastIdIsPrimary = false, result = true;

		try {
			XTableCharts charts = UnoRuntime.queryInterface(XTableChartsSupplier.class, sheet).getCharts();

			//target cell 2-down, 1-right relative to bottom-right of used area. this is not needed actually
			//as we already have 'dataLastRow' so getCellByPosition() is enough, but it's interesting to get
			//in case we want graph width to match used area
			var cursor = sheet.createCursor();
			UnoRuntime.queryInterface(XUsedAreaCursor.class, cursor).gotoEndOfUsedArea(false);
			UnoRuntime.queryInterface(XCellCursor.class, cursor).gotoOffset(1, 2);
			var pos = (com.sun.star.awt.Point) UnoRuntime.queryInterface(XPropertySet.class, cursor)
				.getPropertyValue("Position");
			pos.X = 0;

			for (Map.Entry<String, ViewerInput.ID> col : cols) {
				final String attr = col.getKey();
				final boolean curIdIsPrimary = ViewerInput.ID.isPrimaryId(col.getValue());

				if (curAttr == null) {
					curAttr = attr;
				}
				else if (curAttr.equals(attr)) {
					//accept last column if it's primary without secondary, or only secondary column(s) of
					//corresponding primary, assuming secondaries are always suited as chart data
					if (!lastIdIsPrimary || curIdIsPrimary) {
						attrCol.add(curCol - 1);					//add last column
					}
				}
				else {
					addChartChart(log, sheetIdx, dataLastRow, charts, attrCol, curCol, curAttr, pos);

					attrCol.clear();
					curAttr = attr;
					pos.Y += (CHART_HEIGHT + CHART_GAP);
				}

				++curCol;
				lastIdIsPrimary = curIdIsPrimary;
			}
			addChartChart(log, sheetIdx, dataLastRow, charts, attrCol, curCol, curAttr, pos);
		}
		catch (com.sun.star.lang.IllegalArgumentException e) {
			log.error("Error setting up cell properties: {}", e);
			result = false;
		}
		catch (com.sun.star.container.NoSuchElementException | WrappedTargetException e) {
			log.error("Error accessing chart object: {}", e);
			result = false;
		}
		catch (com.sun.star.uno.Exception e) {
			log.error("Error creating chart instance: {}", e);
			result = false;
		}

		return result;
	}

	/**
	 * Helper function to add chart for single attribute.
	 */
	private void addChartChart(Logger log, short sheetIdx, int dataLastRow,
	XTableCharts charts, List<Integer> attrCol, int curCol, String curAttr, com.sun.star.awt.Point pos)
	throws com.sun.star.uno.Exception {
		//have to use hash as there's character(s) in attribute ('/') that is unsupported as chart name
		//(charts.getByName() will return com.sun.star.container.NoSuchElementException). plus it needs to be
		//globally unique in entire document (not just sheet) so prefixed with sheet index
		//(charts.addNewByName() will return com.sun.star.uno.RuntimeException).
		final String hashAttr = String.format("%d_%s", sheetIdx, Integer.toHexString(curAttr.hashCode()));
		XPropertySet props;

		log.debug("\tchart[{}]='{}'->{}", UnoRuntime.queryInterface(XIndexAccess.class, charts).getCount(),
			curAttr, hashAttr);

		attrCol.add(curCol - 1);									//always add last column

		//timestamp + sub-columns
		CellRangeAddress[] addrs = new CellRangeAddress[1 + attrCol.size()];
		addrs[0] = new CellRangeAddress(sheetIdx, 0, 2, 0, dataLastRow);
		for (int idx = 1; idx <= attrCol.size(); ++idx) {
			final int curColSub = attrCol.get(idx - 1);
			addrs[idx] = new CellRangeAddress(sheetIdx, curColSub, 1, curColSub, dataLastRow);
		}

		charts.addNewByName(hashAttr, new Rectangle(pos.X, pos.Y, CHART_WIDTH, CHART_HEIGHT), addrs, true,
			false);
		final XTableChart chart = UnoRuntime.queryInterface(XTableChart.class, charts.getByName(hashAttr));
		final XChartDocument chartDoc = UnoRuntime.queryInterface(XChartDocument.class,
			UnoRuntime.queryInterface(XEmbeddedObjectSupplier.class, chart).getEmbeddedObject());

		//add main title and data legends
		props = UnoRuntime.queryInterface(XPropertySet.class, chartDoc);
		props.setPropertyValue("HasLegend", true);
		props.setPropertyValue("HasMainTitle", true);
		props = UnoRuntime.queryInterface(XPropertySet.class, chartDoc.getTitle());
		props.setPropertyValue("String", curAttr);

		XDiagram diagram = UnoRuntime.queryInterface(XDiagram.class,
			UnoRuntime.queryInterface(XMultiServiceFactory.class, chartDoc)
				.createInstance("com.sun.star.chart.XYDiagram"));
		chartDoc.setDiagram(diagram);
	}

	/**
	 * Adds data per timestamp to spreadsheet.
	 * @param log Logger object.
	 * @param sheet Target spreadsheet.
	 * @param ts Timestamp for this data, to be output as ISO-8601 format.
	 * @param cols Main/Sub-column sequence to ensure data matches header.
	 * @param data Data mapper from main column header to sub-column data.
	 * @return True if no error has occurred.
	 */
	private boolean addData(Logger log, XSpreadsheet sheet, ZonedDateTime ts,
	SequencedSet<Map.Entry<String, ViewerInput.ID>> cols, Map<String, Map<ViewerInput.ID, String>> data,
	int row) {
		int curCol = 1;
		boolean result = true;

		try {
			sheet.getCellByPosition(0, row).setFormula(ts.format(DateTimeFormatter.ISO_LOCAL_DATE_TIME));
			for (Map.Entry<String, ViewerInput.ID> col : cols) {
				sheet.getCellByPosition(curCol, row).setFormula(data.get(col.getKey()).get(col.getValue()));
				++curCol;
			}
		}
		catch (com.sun.star.lang.IndexOutOfBoundsException e) {
			log.error("Invalid cell range: {}", e);
			result = false;
		}

		return result;
	}

	/**
	 * Adds column headers to spreadsheet. Timestamp column is at far-left, and each main column will be
	 * divided to sub column(s) for each {@link ViewerInput.ID} enum members.
	 * @param log Logger object.
	 * @param sheet Target spreadsheet.
	 * @param data Data mapper from main column header to sub-column data.
	 * @return Main/Sub-column header sequence if no error has occurred, or null.
	 */
	private SequencedSet<Map.Entry<String, ViewerInput.ID>> addHeader(Logger log, XSpreadsheet sheet,
	SequencedMap<String, Map<ViewerInput.ID, String>> data) {
		final ViewerInput.ID[] PrimIds = ViewerInput.ID.getPrimaryIds();
		final Map<ViewerInput.ID, ViewerInput.ID[]> SecIds = ViewerInput.ID.getSecondaryMapping();
		LinkedHashSet<Map.Entry<String, ViewerInput.ID>> cols = new LinkedHashSet<>();
		XCellRange cellRng;
		int curCol = 1;												//skip timestamp column
		boolean result = true;

		try {
			sheet.getCellByPosition(0, 0).setFormula("Timestamp (UTC)");
			cellRng = sheet.getCellRangeByPosition(0, 0, 0, 1);
			UnoRuntime.queryInterface(XMergeable.class, cellRng).merge(true);

			for (Map.Entry<String, Map<ViewerInput.ID, String>> entry : data.entrySet()) {
				final String attr = entry.getKey();
				final Set<ViewerInput.ID> vals = entry.getValue().keySet();
				int subColQt = 0;

				sheet.getCellByPosition(curCol, 0).setFormula(attr);//main column part
				for (ViewerInput.ID primId : PrimIds) {				//sub column part
					subColQt = addHeaderCol(sheet, attr, primId, curCol, subColQt, cols);

					final ViewerInput.ID[] primSecIds = SecIds.get(primId);
					if (primSecIds != null) {
						for (ViewerInput.ID primSecId : primSecIds) {
							if (vals.contains(primSecId)) {
								subColQt = addHeaderCol(sheet, attr, primSecId, curCol, subColQt, cols);
							}
						}
					}
				}

				cellRng = sheet.getCellRangeByPosition(curCol, 0, curCol + subColQt - 1, 0);
				UnoRuntime.queryInterface(XMergeable.class, cellRng).merge(true);

				curCol += subColQt;
			}
		}
		catch (com.sun.star.lang.IndexOutOfBoundsException e) {
			log.error("Invalid cell range: {}", e);
			result = false;
		}

		return result ? cols : null;
	}

	/**
	 * Helper function to add single header sub column.
	 */
	private int addHeaderCol(XSpreadsheet sheet, String attr, ViewerInput.ID id, int curCol, int curSubCol,
	Set<Map.Entry<String, ViewerInput.ID>> cols) throws com.sun.star.lang.IndexOutOfBoundsException {
		sheet.getCellByPosition(curCol + curSubCol, 1).setFormula(id.label);
		cols.add(new AbstractMap.SimpleImmutableEntry<>(attr, id));
		return curSubCol + 1;
	}
}