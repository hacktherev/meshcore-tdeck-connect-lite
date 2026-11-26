#pragma once
// MeshCore companion protocol, taken from
// meshcore-dev/MeshCore examples/companion_radio/MyMesh.cpp

#define CMD_APP_START                 1
#define CMD_SEND_TXT_MSG              2
#define CMD_SEND_CHANNEL_TXT_MSG      3
#define CMD_GET_CONTACTS              4
#define CMD_GET_DEVICE_TIME           5
#define CMD_SET_DEVICE_TIME           6
#define CMD_SEND_SELF_ADVERT          7
#define CMD_ADD_UPDATE_CONTACT        9
#define CMD_SYNC_NEXT_MESSAGE         10
#define CMD_RESET_PATH                13
#define CMD_REMOVE_CONTACT            15
#define CMD_GET_BATT_AND_STORAGE      20
#define CMD_DEVICE_QUERY              22
#define CMD_SEND_LOGIN                26
#define CMD_SEND_STATUS_REQ           27
#define CMD_GET_CHANNEL               31

#define RESP_CODE_OK                  0
#define RESP_CODE_ERR                 1
#define RESP_CODE_CONTACTS_START      2
#define RESP_CODE_CONTACT             3
#define RESP_CODE_END_OF_CONTACTS     4
#define RESP_CODE_SELF_INFO           5
#define RESP_CODE_SENT                6
#define RESP_CODE_CONTACT_MSG_RECV    7
#define RESP_CODE_CHANNEL_MSG_RECV    8
#define RESP_CODE_CURR_TIME           9
#define RESP_CODE_NO_MORE_MESSAGES    10
#define RESP_CODE_BATT_AND_STORAGE    12
#define RESP_CODE_DEVICE_INFO         13
#define RESP_CODE_CONTACT_MSG_RECV_V3 16
#define RESP_CODE_CHANNEL_MSG_RECV_V3 17
#define RESP_CODE_CHANNEL_INFO        18
#define RESP_CODE_CHANNEL_DATA_RECV   27

#define PUSH_CODE_ADVERT              0x80
#define PUSH_CODE_PATH_UPDATED        0x81
#define PUSH_CODE_SEND_CONFIRMED      0x82
#define PUSH_CODE_MSG_WAITING         0x83
#define PUSH_CODE_LOGIN_SUCCESS       0x85
#define PUSH_CODE_LOGIN_FAIL          0x86
#define PUSH_CODE_STATUS_RESPONSE     0x87
#define PUSH_CODE_LOG_RX_DATA         0x88
#define PUSH_CODE_NEW_ADVERT          0x8A
#define PUSH_CODE_CONTACT_DELETED     0x8F
#define PUSH_CODE_CONTACTS_FULL       0x90

#define ADV_TYPE_CHAT                 1
#define ADV_TYPE_REPEATER             2
#define ADV_TYPE_ROOM                 3
#define ADV_TYPE_SENSOR               4

#define TXT_TYPE_PLAIN                0
#define TXT_TYPE_CLI_DATA             1
#define TXT_TYPE_SIGNED_PLAIN         2

#define PUB_KEY_SIZE                  32
#define MAX_PATH_SIZE                 64
#define OUT_PATH_UNKNOWN              0xFF
#define MAX_TEXT_LEN                  133
#define MAX_FRAME                     256
