# Migrating <interface> from <old> to <new>

> Template for a migration document ([stability policy](sdk-stability.md)). Copy it, fill every section, delete the quoted notes. A `breaking` entry of the API version log names the finished document.

## Who must act

> Which packages, mods or scripts are affected, and who can ignore this.

## What stays working, and until when

> What the old form still does, in which releases, and what would end it. State a date or release only if it has been decided.

## What changes

> One row per removed or changed item: old form, new form, what differs in behaviour.

## Steps

> Numbered commands that run as written on a project-authored example. Say how the reader proves the result equals the old one.

## What the steps do not prove

> Behaviour the comparison above cannot see.

## Example and test

> The synthetic example the steps run on, and the test that runs them. A guide whose steps no test runs says so.
