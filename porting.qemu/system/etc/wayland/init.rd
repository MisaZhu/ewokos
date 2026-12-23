@export TZ=CST-8
@/bin/ipcserv /drivers/logd /dev/log
@/bin/ipcserv /drivers/virt/ttyd /dev/tty0
@/bin/ipcserv /sbin/sessiond
@/bin/ipcserv /drivers/nulld /dev/null
@/bin/ipcserv /drivers/piped /dev/pipe0
@/bin/ipcserv /drivers/ramfsd /tmp
@/bin/ipcserv /drivers/timerd
@/bin/ipcserv /drivers/timed /dev/time
@/bin/bgrun /drivers/virt/snd /dev/sound0
@/bin/ipcserv /drivers/virt/g2dd /dev/g2d
@/bin/ipcserv /drivers/displaymand
@/bin/ipcserv /drivers/virt/fbdisplayd /dev/disp0
@/bin/ipcserv /drivers/fontd
@/bin/ipcserv /drivers/virt/keybd /dev/keyb0
@/bin/ipcserv /drivers/virt/moused /dev/mouse0
@/bin/load_font
@/bin/ipcserv /drivers/virt/net /dev/eth0
@/bin/bgrun /drivers/netd /dev/net0 /dev/eth0
@/bin/bgrun /bin/wlsession
