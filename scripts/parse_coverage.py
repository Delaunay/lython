
import xml.etree.ElementTree as ET
import argparse
import csv

parser = argparse.ArgumentParser()
parser.add_argument('--report')
parser.add_argument('--csv')
parser.add_argument('--template')
parser.add_argument('--target')
parser.add_argument('--summary', help='gcovr --json-summary output, for the function coverage')
args = parser.parse_args()

# Append coverage to the database
report = ET.parse(args.report)
root = report.getroot()
newrow = dict(root.attrib)

# the cobertura report has no function coverage, gcovr's json summary has it
if args.summary:
    import json

    try:
        with open(args.summary, encoding='utf-8') as file:
            summary = json.load(file)
        covered = int(summary.get('function_covered', 0))
        total = int(summary.get('function_total', 0))
        newrow['functions-covered'] = str(covered)
        newrow['functions-valid'] = str(total)
        newrow['function-rate'] = str(covered / total) if total else ''
    except (OSError, ValueError) as err:
        print(f"could not read the function coverage from {args.summary}: {err}")


def is_failed_run(row):
    """A run that covered no line failed (build or tests crashed before writing coverage)"""
    try:
        return int(float(row.get('lines-covered') or 0)) == 0
    except ValueError:
        return True

cols = []
rows = []

def append_unique(array, elts):
    for elt in elts:
        if elt not in array:
            array.append(elt)


with open(args.csv, encoding='utf-8', newline='') as csvfile:
    reader = csv.DictReader(csvfile)

    for row in reader:
        append_unique(cols, row.keys())
        # failed runs recorded before they were filtered
        if not is_failed_run(row):
            rows.append(row)

if not is_failed_run(newrow):
    append_unique(cols, newrow.keys())
    rows.append(newrow)
else:
    print("coverage run failed (no line covered), it is not added to the history")

with open(args.csv, 'w', newline='') as csvfile:
    writer = csv.DictWriter(csvfile, fieldnames=cols)
    writer.writeheader()

    for row in rows:
        writer.writerow(row)

# Generate the badge coverage from the last valid run
coverage = float(rows[-1]['line-rate']) if rows else 0.0

with open(args.template, encoding='utf-8', newline='') as file:
    template = file.read()

template = template.replace('COVERAGE_VALUE', f'{coverage * 100:.0f}')

with open(args.target, 'w') as file:
    file.write(template)
