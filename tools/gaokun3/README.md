# Gaokun3 paired image verification

This tool is pinned to one captured GPT and one exact pre-update partition pair.
It is not a general removable-media utility. Keep the immutable private backup
outside the repository. The source is the first 577 MiB and the tail is the last
1 MiB of the original device. The paired candidates are a 64 MiB EFI filesystem
and a 512 MiB ext3 filesystem.

Run the following *offline* as an ordinary user in this directory. The bundle
must contain source.img, tail.img, esp.img, root-original.img, esp-new.img and
root-new.img. The first command exercises in-memory disks. The second only
prints a proposed command.

```sh
/usr/bin/python3 -B test_offline.py "$BUNDLE"
/usr/bin/python3 -I -S -B flash.py --command "$BUNDLE"
```

Inspect the source, independently verify the candidate digests, and review
the literal command before any authorized transfer. Never automatically evaluate
generated output. The printed command writes the device after sudo and the
identity checks. Run it only with a verified backup, an expressly approved
target and both partitions unmounted. Do not run a mutable file with sudo.
The literal command pins both the code and target bytes. Isolated Python
executes only the single in-memory verified code buffer and reads all images
under the invoking user's effective IDs before opening a disk.

Only the two existing partitions are written. GPT and unallocated areas
remain unchanged. The updater requests disk cache synchronization, reads each
written range, and performs a final full read. An error triggers attempted
rollback while the device and process remain available. Loss of power, removal
or a failed rollback may require separate recovery from the original backup.
