# xprocs activity monitor

Follow the [Native Shell build instructions](../nsh/README.md) to enable `NSH=yes` on AArch64 EwokOS. In Applications, click the green waveform icon labeled **xprocs** at the top left or search for **Processes**. You can also run `/apps/xprocs/xprocs`. The classic interface remains available at `/apps/xprocs/xprocs-classic` and is the default when you build without NSH.

## Investigate a CPU spike

1. Watch the CPU graph. The vertical scale adjusts to the highest load in the visible samples. The upper limit appears below the graph.
2. Click a peak to enter **History**. The process table, core loads and physical memory usage all show the selected sample. Click another point to inspect it, or click **Live** to resume sampling.
3. Select a core and sort by CPU or memory. Click a process to see its state, parent PID, user and command line. Click the row again or click the details panel to close it. Search matches process names, command lines, PIDs and usernames.

Use the mouse wheel over the table or the buttons below it to change pages.

**Pause** stops sampling while system processes continue to run. The graph shows samples in capture order, normally about one second apart. Sampling also stops in History. The app keeps up to 60 complete snapshots in memory with a budget of about 4,096 process records. It always retains the latest snapshot.

System CPU usage averages busy time across cores, including kernel time. Process CPU usage combines thread usage, so a process can exceed 100% when using multiple cores. The thread count excludes the main process. Process memory measures the heap reported by the kernel. The system memory card shows physical memory usage.

## Build and test

The main window selects the [Widget++ backend](../nsh/README.md#using-widget-with-nsh-xwin) with `renderer="nsh-xwin"`. Search uses EditLine, process rows and column headings use Button, and the CPU graph uses Canvas.

QuickJS loads `res/App.tsx` directly. The read-only snapshot API in `../nsh/process.c` is available only to the entry point `/apps/xprocs/res/App.tsx`. Install matching builds of `/apps/nsh` and `/apps/xprocs`. For the pinned launcher, update `/apps/xapps/xapps` and reopen Applications. To apply TSX-only changes, replace the TSX file and reopen xprocs.

After building virt with NSH, run the interaction test from the repository root. On macOS you can add `--hvf`.

```sh
python3 porting.qemu/test_xprocs_nsh.py --output /tmp/xprocs-test
```

Add `--layout` to test maximizing, restoring and resizing the window without the interaction observer.
