# tools/imx

A board's package for the page [console/imx](../../console/imx): everything the page needs to know of one i.MX 6 or
i.MX 7 board, in one file.

    python3 tools/imx/pack.py board.json myboard.imxboard

A board whose U-Boot is built with its memory settings needs no package to start: give the page `u-boot.imx` as it is.
A package adds the storage:

```json
{
  "format": "imxboard/1",
  "name": "My board",
  "note": "Boot switch to USB, then power.",
  "files": { "uboot": "u-boot-dtb.imx" },
  "start": [{ "imx": "uboot" }],
  "install": {
    "part": "rootfs",
    "survey": ["mmc dev 0", "part list mmc 0"],
    "expect": "is current device",
    "keep": { "text": "\"factory\"", "why": "This board has its maker's software: nothing is written." },
    "layout": ["setenv d {uuid1}", "setenv r {uuid2}", "setenv n name=rootfs,start=4MiB,size=-",
               "setenv p \"uuid_disk=$d;$n,uuid=$r\"", "gpt write mmc 0 $p", "part list mmc 0"],
    "laid": "\"rootfs\"",
    "verify": { "start": ["part start mmc 0 1 s", "printenv s"], "read": "mmc read 90000000 {block} {blocks}", "ram": "90000000" }
  },
  "boot": ["sysboot mmc 0:1 any 0x8a000000 /boot/extlinux/extlinux.conf"]
}
```

- `start`: what is done with the boot ROM; the steps are listed at the top of [imx.js](../../console/imx.js). A board whose memory
  needs a program of its own gets it with `write`, `run` and `check`. `restart` is the same for a board that can cut its own power.
- `usb`: `[{ "vendorId": …, "productId": … }]`, for a chip whose USB identity has been fused to another.
- `install.survey`: U-Boot commands whose output must hold `expect` before anything is written, and must not hold
  `keep.text`. `layout` divides the storage (`{uuid1}` is a new identifier each time), and its last output must hold `laid`.
- `install.verify`: what was written is read back into the board's memory at `ram`, 64 MB at a time, and compared by checksum.
  `start` ends in the partition's first block, in hexadecimal.
- `boot`: the last command does not come back.
- A command holds 55 characters: fastboot's 64 without `oem run:`. Longer ones go through U-Boot's variables, as above.
- `"uboot": { "file": "u-boot-dtb.bin", "at": "87800000" }` puts a vector table in front of a plain program.

A package holds whatever files you put in it. Share it only if you may share them.
