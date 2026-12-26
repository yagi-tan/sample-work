# [manga-reader](./manga-reader)

This folder contains unfinished implementation of really basic image viewer desktop GUI application, done for the sake of learning modules feature found in JDK9+ (previously have been using JDK8). It's kinda working, but there's bug when rotating image.

# [smartctl-db](./smartctl-db)

Parser and viewer for SMART data from `smartctl`. Initially the data from multiple SSD/HDD units are collected in single text file separated by disk labels and timestamps, and that quickly becomes unwieldy; input format for the parser reflects this history. Currently only LibreOffice is supported for data viewing (as graphs in Calc) with Gnuplot as next target, and there's disconnection between parser and viewer (viewer consumes only .csv file(s) exported from parser SQLite .db). It's written in Java and SQL to reexperience developing in those after some blank.