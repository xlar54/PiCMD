# GEOS/Wheels partition read test

Build artifact: `partition-test.cvt`, a GEOS Convert file for **GEOS64 and
Wheels64**. This build rejects GEOS128/Wheels128. It is separate from the PiCMD
firmware and requires no kernel replacement or option changes.

Use GEOS CONVERT to convert the CVT into the application **Partition Test**.
Copy the converted application onto the CMD HD partition you want to test and
launch it there. The test uses its launch device; it does not change partitions
or write disk data. The startup screen shows the device number.

Press **T** for all partition names, or **H** for the current volume header.
Press any key during a test to stop after the current disk operation returns.
Results stay on screen until you press **RETURN** to exit to the desktop.
In version 1.1, an H run with failures shows a second page on RETURN. Photograph
both pages; another RETURN exits.

## What each mode measures

- **T — partition table:** scans slots 0–254 with the binary CMD `G-P` command.
  The first complete sweep records the reference; later sweeps compare the
  partition type, reserved byte, number, and 16 name bytes. Empty slots compare
  as empty. One pass is one complete sweep. Reads include empty slots and the
  first reference sweep. This uses ordinary IEC, matching Wheels's partition
  information query; it does **not** test the GEOS block-transfer protocol.
- **H — current volume header:** repeatedly calls the installed GEOS driver's
  `GetDirHead`, comparing all 256 bytes in the normalized header buffer, including
  the disk name. One pass is one successful repeat read after the reference
  read. This exercises the installed driver's read path; use the serial CMD HD
  driver, not a RAM disk or parallel connection. It does not enumerate or switch
  partitions. On the same drive, partition names and volume names can differ.

Both modes compare raw bytes before converting names for display. They retain
the first differing partition, byte offset, and expected/received values.
Version 1.1 also saves the first eight differing H bytes with their read numbers,
copies each header to application RAM before comparison, checks a duplicate of
the reference for changes, and immediately retries each mismatched H read.
`Retry OK` means the retry matched the reference, `Bad` means it still differed,
and `I/O` means the retry failed. Retry calls are separate from the main read and
error counters. The RAM guard can detect changes to one reference copy; it does
not rule out every possible memory fault. H continues after a recovered mismatch.
`Changed reads` counts transfers with at least one difference; `Changed bytes`
counts all differing bytes across those transfers. `OR $03` counts differences
where the received byte equals the reference byte with both low bits set, as in
`E` ($45) becoming `G` ($47). It is evidence of the reported pattern, not proof
of its cause. I/O failures stop the run and are counted separately.

The reference is the first successful read, not an independently verified
copy. Consistently damaged data can therefore pass. A corrupt initial reference
can cause later good reads to count as differences. The H mode restores its
reference header in GEOS RAM on exit; it never writes that buffer to disk.

## Suggested bench run

1. Keep the current firmware and options fixed. Launch from WHEELS64 and run
   **H** for at least 1,000 reads, longer if convenient. Stop and photograph the
   counters. The count is a suggested starting point, not a pass/fail guarantee.
2. Run **T** for at least 10 complete sweeps. Stop and record the counters.
3. Repeat H from a native partition using a compatible native GEOS driver.
   Record OS/version, partition type, device number, C64/Ultimate64 model,
   serial/parallel connection, firmware revision, and elapsed wall time.
4. Investigate any I/O errors or changed bytes. Do not rename partitions or
   modify the volume during a run. Use a known-good image or backup when
   comparing firmware: the test cannot distinguish existing image damage from
   stable, correct data.

PR #19 also used a full GDOS64 installation onto a fresh native partition.
That read/write workload is a separate follow-up test; passing these read-only
loops is not equivalent to passing installation or proving corruption absent.
For the September 26 investigation, use version 1.1 and stop after a few changed
reads to capture both result pages. See `INVESTIGATION.md` for the existing
evidence; repeating T is not necessary to reproduce the H-only symptom.

## Build and software checks

Install cc65 on PATH, then run:

```
python tools/geos-partition-test/build.py
python tools/geos-partition-test/check.py
```

The second command requires the Python package `py65`. It runs the compiled
6502 serial routine against simulated KERNAL calls, checks binary responses,
EOI/final-byte handling, buffer bounds and error cleanup, and runs both compiled
application modes against simulated GEOS entry points. It injects the `E` to
`G` corruption, verifies counters and the saved mismatch, and checks key-stop
and return to desktop. These are software checks, not hardware validation.

The build fills the sequential CVT's load-end and block-count fields, which
grc65 leaves as placeholders. The first two 254-byte CVT records contain the
directory entry and file information; the remainder is the executable payload.

Reference material:

- [PR #19 and hardware test discussion](https://github.com/xlar54/PiCMD/pull/19)
- [Wheels partition browser source](https://github.com/mist64/geos/blob/master/kernal/wheels/partition.s)
- [cc65 GEOS library](https://cc65.github.io/doc/geos.html)

No third-party GEOS kernel or disk driver is included in the artifact.
