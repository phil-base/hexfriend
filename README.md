# hexfriend

An interactive command-line hex file editor. Loads a file into memory and lets you view, insert, remove, and change bytes, then save the result to a new file.

## Usage

```
$ ./hexfriend
Enter file name: myfile.bin
```

Once loaded, a menu-driven interface offers:

1. View entire file
2. Set window size (bytes per display row, max 20)
3. View segment (view N bytes from a given offset)
4. Insert data (enter bytes one at a time at an offset)
5. Remove data (delete N bytes from an offset)
6. Change data (overwrite bytes from an offset)
7. Create new file (write current buffer to a named file)
8. Toggle display mode (hex ↔ ASCII)
9. Quit

Display shows a line number prefix followed by byte values in the current display mode. Non-printable bytes display as `*` in ASCII mode.

The file is loaded into a resizable in-memory buffer (chunks of 32 KB). Only the first 32 KB of large files is read.

## Building

```sh
make
```
