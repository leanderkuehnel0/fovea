# A still's EXIF (E-PL3 v1.6): research notes

How the firmware writes a still's EXIF, and how the `main` plugin's `main_exif.c` fills in a
manual lens and the film look. Static analysis of `main-code-01` unless marked [camera].
Addresses are runtime addresses; strings sit at file offset + 0x6E601420.

## What a lens without contacts leaves [camera]

P1016296.JPG and others, all taken with a manual lens:

| Tag | Value | Size |
|---|---|---|
| ExifIFD FocalLength | 0/10 | |
| ExifIFD FNumber | 0/10 | |
| ExifIFD MaxApertureValue | 0/256 | |
| Olympus Equipment LensType | 0 x 6 ("None") | |
| Olympus Equipment LensModel | empty | char[32] |
| Olympus Equipment MaxApertureAtMin/MaxFocal, Min/MaxFocalLength, MaxAperture | 0 | u16 each |
| IFD0 ImageDescription | "OLYMPUS DIGITAL CAMERA", space padded, NUL last | char[32] |

There is no FocalLengthIn35mmFormat and no EXIF LensModel (0xA434): EXIF version 0221.

## The tag table and the record

- **The record:** a still's EXIF lives in a record of 0x3F28 bytes (EXIFPARAM, debug print
  0x6E7B9C02).
- **The tag table:** a table at 0x6E9FBF8C, 106 records of {u16 tag, u16 type, u32 size, u32
  offset}, gives each tag's type, size and offset in the record. Per IFD and file type, the
  serializer takes pointer lists into it at 0x6E9FD390, 0x6E9FD55C, 0x6E9FD9A4, 0x6E9FDB48,
  0x6E9FDF54 and 0x6E9FE028.

The tags `main_exif.c` writes:

| Offset | Tag | Type |
|---|---|---|
| +0x5A8 | 0x010E ImageDescription | char[32] |
| +0x568 | 0x013B Artist | char[64] |
| +0x824 | 0x8298 Copyright | char[64] |
| +0x888 | 0x9286 UserComment | 125 bytes |
| +0x940 | 0x9205 MaxApertureValue | rational |
| +0x950 | 0x920A FocalLength | rational |
| +0x958 | 0x829D FNumber | rational |
| +0xA5E | Equipment 0x0201 LensType | u8[6] |
| +0xA84 | Equipment 0x0203 LensModel | char[32] |
| +0xAA8, +0xAAA | Equipment 0x0205, 0x0206 MaxApertureAtMin/MaxFocal | u16 |
| +0xAAC, +0xAAE | Equipment 0x0207, 0x0208 Min/MaxFocalLength | u16 |
| +0xAB2 | Equipment 0x020A MaxAperture | u16 |

- **Encodings:** rationals are u32 numerator then u32 denominator, little-endian, as in the file.
  APEX apertures (MaxApertureValue, and the Equipment apertures as ExifTool reads them) are
  256 x Av, Av = 2 log2 N.
- **Where values sit:** a value over 4 bytes is written in the file at TIFF offset `offset + 716`
  (for a JPEG). The record is a mirror of the TIFF data area: ImageDescription at TIFF 0x874 =
  0x5A8 + 0x2CC.

## The serializer

exif_serialize 0x6E8DBAF2 (A0 = record, A1 = output: TIFF header; `firmware.toml`):

1. It writes "II", then 42, or "RO" for an ORF (record +0x3A08 = 2).
2. It sets the IFD offsets in the record (ExifIFD at +0x864, MakerNote at +0x884, the maker
   note's sub-IFDs at +0x9C0..+0x9D0).
3. It writes each IFD through 0x6E8DBFCB from the tag lists. Values of up to 4 bytes go inline,
   read from the record; longer ones get their offset in the data area.
4. At its end (0x6E8DBF8A..0x6E8DBFC1) it copies record +0..+0x9BC, then the maker note part
   from +0x9C0, into the output.

So the record's contents when the serializer is called are the file's. Its callers:

- 0x6E8E8D63: the still recording module; the output follows "Exif\0\0" in the APP1 buffer.
- 0x6E8EE16A.

Both use `call [d2,d3,a2,a3],0x24`; its only RET is 0x6E8DBFC8, and neither caller reads D0.

## The plugin (`main_exif.c`, built 2026-11-18, not yet run on the camera)

Settings page "Lens":

- **"Lens focal":** Off, or 7.5 to 500 mm.
- **"Lens aperture":** f/0.95 to f/22.

The hook on exif_serialize saves the bytes it changes, writes the values, calls the original and
puts the saved bytes back. It writes:

- **With "Lens focal" set**, when the record has FocalLength and FNumber 0 (no lens reported its
  values):
  - FocalLength (tenths / 10) and FNumber (hundredths / 100). FNumber is the option's value: the
    camera cannot read the aperture ring.
  - MaxApertureValue (256 x Av / 256).
  - LensModel ("Manual 50mm F1.8").
  - The Equipment focal lengths (mm) and apertures (256 x Av).

  A lens with contacts keeps its values.
- **With a film look on:** ImageDescription is the look's name and strength ("Reggie Portra 70%",
  space padded like the camera's).

The same record also serializes the ORF, which gets the same values.

## Open

- The camera test: the tags in a JPEG and an ORF, ExifTool's reading of the Equipment apertures,
  and that a lens with contacts keeps its values.
- What Lightroom and others show as the lens. LensType stays "None": there is no Olympus id for a
  manual lens.
