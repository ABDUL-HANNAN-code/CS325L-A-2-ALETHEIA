# Final report

`ALETHEIA-OS-Report.pdf` is the semester-project report for ALETHEIA OS. It
covers:

1. Overview and status
2. System design
3. Module 1: verification, reports and dashboard
4. Module 2: chain of custody
5. Module 3: evidence acquisition
6. Integration
7. Extra feature: evidence write protection
8. Testing
9. Member contributions
10. Known limitations

Screenshots are in `assets/` and charts come from `../graphs/`.

## Regenerate the PDF

The PDF is built with ReportLab (pure-Python) from the same measured CSVs in
`graphs/` and the text in this repository:

```sh
sudo apt-get install -y python3-reportlab   # once
python3 report/build_report.py              # writes report/ALETHEIA-OS-Report.pdf
```

The generator reads `graphs/verify_results.csv`, `chain_results.csv`,
`acquisition_results.csv`, `environment.txt` and `protection_matrix.png`, so the
report shows the committed experiment data. `report/assets/` holds the
screenshots.

## Honesty notes

* Every number in the report was measured on this code. The extra feature was
  tested in virtual machines, and the report says so.
* The team commit ownership rule is described in `CONTRIBUTORS.md`; the
  report lists the module split as implemented.
