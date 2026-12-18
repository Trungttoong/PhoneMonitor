package com.phonemonitor;

/** Wire protocol shared with the Windows app (windows/src/protocol.h). */
final class Protocol {
    static final int VERSION = 8;
    static final String SOCKET_NAME = "phonemonitor";

    // phone -> pc
    static final int MSG_HELLO = 0x01;
    static final int MSG_TOUCH = 0x02;
    static final int MSG_REQ_IDR = 0x03;
    static final int MSG_FRAME_ACK = 0x04;
    // pc -> phone
    static final int MSG_VIDEO_CONFIG = 0x10;
    static final int MSG_VIDEO_FRAME = 0x11;
    static final int MSG_PC_HELLO = 0x12; // pc -> phone, empty: "PC (re)started, greet me"

    static final int TOUCH_DOWN = 0;
    static final int TOUCH_MOVE = 1;
    static final int TOUCH_UP = 2;

    private Protocol() {}
}
