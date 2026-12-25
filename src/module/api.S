/* made by tools/mkapi.py from modules.def: do not edit */
	.section .api,"ax"
	.balign 4
	goto memcpy
	.balign 4
	goto memset
	.balign 4
	goto APPS_FormatMhz
	.balign 4
	goto APPS_PutInt
	.balign 4
	goto APP_AprsConf
	.balign 4
	goto APP_Channel
	.balign 4
	goto APP_ChannelMode
	.balign 4
	goto APP_ChannelName
	.balign 4
	goto APP_CopySave
	.balign 4
	goto APP_Heard
	.balign 4
	goto APP_HeardClear
	.balign 4
	goto APP_HoldSaves
	.balign 4
	goto APP_OwnSide
	.balign 4
	goto APP_SetAprsConf
	.balign 4
	goto APP_SetChannelMode
	.balign 4
	goto APP_Side
	.balign 4
	goto APP_Step
	.balign 4
	goto APP_TuneChannel
	.balign 4
	goto APP_TuneFreq
	.balign 4
	goto APP_TxRefused
	.balign 4
	goto APP_Vfo
	.balign 4
	goto AX25_BuildUi
	.balign 4
	goto AX25_ParseCall
	.balign 4
	goto AX25_ToText
	.balign 4
	goto BATTERY_Millivolts
	.balign 4
	goto BATTERY_Percent
	.balign 4
	goto BATTERY_Raw
	.balign 4
	goto BK4819_CssScanRead
	.balign 4
	goto BK4819_CssScanStart
	.balign 4
	goto BK4819_GetRSSI
	.balign 4
	goto BK4819_ReadRegister
	.balign 4
	goto BK4819_WriteRegister
	.balign 4
	goto BTPAIR_Enter
	.balign 4
	goto BTPAIR_Key
	.balign 4
	goto BTPAIR_Leave
	.balign 4
	goto BTPAIR_Tick
	.balign 4
	goto BT_Backend
	.balign 4
	goto BT_Caps
	.balign 4
	goto BT_GetAddress
	.balign 4
	goto BT_Init
	.balign 4
	goto BT_IsAvailable
	.balign 4
	goto BT_IsConnected
	.balign 4
	goto BT_LeAdvStart
	.balign 4
	goto BT_LeAdvStop
	.balign 4
	goto BT_LePoll
	.balign 4
	goto BT_LeScanStart
	.balign 4
	goto BT_LeScanStop
	.balign 4
	goto BT_Send
	.balign 4
	goto CALIB_Present
	.balign 4
	goto CHANNEL_Load
	.balign 4
	goto CHANNEL_Next
	.balign 4
	goto CRASH_Restarted
	.balign 4
	goto CRASH_Safe
	.balign 4
	goto FLASH_Read
	.balign 4
	goto FSKRX_Poll
	.balign 4
	goto FSKRX_Start
	.balign 4
	goto FSKRX_Stat
	.balign 4
	goto FSKRX_Stop
	.balign 4
	goto MON_BtReceive
	.balign 4
	goto MON_Event
	.balign 4
	goto MON_Line
	.balign 4
	goto MORSE_DecReset
	.balign 4
	goto MORSE_DecTick
	.balign 4
	goto MORSE_DecWpm
	.balign 4
	goto MORSE_SendStart
	.balign 4
	goto MORSE_SendTick
	.balign 4
	goto PROGRAM_BtReceive
	.balign 4
	goto PROGRAM_PollBt
	.balign 4
	goto RADIO_Apply
	.balign 4
	goto RADIO_Beep
	.balign 4
	goto RADIO_CwKey
	.balign 4
	goto RADIO_EndTx
	.balign 4
	goto RADIO_ProbeBegin
	.balign 4
	goto RADIO_ProbeEnd
	.balign 4
	goto RADIO_ProbeLevel
	.balign 4
	goto RADIO_ProbeListen
	.balign 4
	goto RADIO_ProbeRssi
	.balign 4
	goto RADIO_Rssi
	.balign 4
	goto RADIO_SendAfsk
	.balign 4
	goto RADIO_StartTx
	.balign 4
	goto RADIO_State
	.balign 4
	goto RADIO_TxRefusal
	.balign 4
	goto RADIO_TxTone
	.balign 4
	goto RADIO_TxToneOff
	.balign 4
	goto RADIO_TxToneSilence
	.balign 4
	goto SCRATCH_Get
	.balign 4
	goto ST7735S_FillRect
	.balign 4
	goto SYSTEM_DelayMs
	.balign 4
	goto SYSTEM_DelayUs
	.balign 4
	goto SYSTEM_Ms
	.balign 4
	goto SYSTEM_Raw
	.balign 4
	goto SYSTEM_TicksPerSec
	.balign 4
	goto SYSTEM_WatchdogClear
	.balign 4
	goto TEXT_End
	.balign 4
	goto TEXT_Key
	.balign 4
	goto TEXT_Line
	.balign 4
	goto TEXT_ModeName
	.balign 4
	goto TEXT_Start
	.balign 4
	goto TONE_Format
	.balign 4
	goto TONE_FromCtcss
	.balign 4
	goto TONE_FromDcsWord
	.balign 4
	goto TONE_Kind
	.balign 4
	goto TXLOCK_Mode
	.balign 4
	goto TXLOCK_ModeName
	.balign 4
	goto TXLOCK_Region
	.balign 4
	goto TXLOCK_RegionName
	.balign 4
	goto UI_FormatDec
	.balign 4
	goto UI_FormatFreq
	.balign 4
	goto UI_FormatHex
	.balign 4
	goto UI_GameCell
	.balign 4
	goto UI_GameFrame
	.balign 4
	goto UI_GameScore
	.balign 4
	goto UI_InfoDraw
	.balign 4
	goto UI_MenuDraw
	.balign 4
	goto UI_MeterDraw
	.balign 4
	goto UI_PrintPadded
	.balign 4
	goto UI_PrintString
	.balign 4
	goto UI_SpectrumBar
	.balign 4
	goto UI_SpectrumFrame
	.balign 4
	goto UI_SpectrumPeak
	.balign 4
	goto UI_TitleBar
	.balign 4
	goto UI_TitleRight
	.balign 4
	goto VERSION_Build
	.balign 4
	goto RADIO_StepAt
	.balign 4
	goto RADIO_StepN
	.balign 4
	goto FSKRX_Inverted
	.balign 4
	goto FSKRX_Raw
	.balign 4
	goto FSKRX_SetSync
	.balign 4
	goto BTLE_Reports
	.balign 4
	goto ST7735S_SetWindow
	.balign 4
	goto ST7735S_PushPixel
	.balign 4
	goto ST7735S_End
	.balign 4
	goto APP_TimerSet
	.balign 4
	goto EXTFLASH_Read
	.balign 4
	goto EXTFLASH_Program
	.balign 4
	goto BK4819_TakeFlags
	.balign 4
	goto BT_AclSend
	.balign 4
	goto NAME_Set
	.balign 4
	goto STORE_Put
	.balign 4
	goto ll_hci_create_conn
	.balign 4
	goto ll_hci_create_conn_cancel
	.balign 4
	goto ll_hci_disconnect
	.balign 4
	goto le_hci_send_acl_packet
	.balign 4
	goto APP_Malloc
	.balign 4
	goto APP_Notify
	.balign 4
	goto APP_Background
	.balign 4
	goto BT_Raw
	.balign 4
	goto free
	.balign 4
	goto CRYPT_Sha256
	.balign 4
	goto CRYPT_Hmac
	.balign 4
	goto CRYPT_EdKey
	.balign 4
	goto CRYPT_EdSign
	.balign 4
	goto CRYPT_EdCheck
	.balign 4
	goto CRYPT_X25519
	.balign 4
	goto CRYPT_Seal
	.balign 4
	goto CRYPT_Open
	.balign 4
	goto FMRX_Open
	.balign 4
	goto FMRX_Close
	.balign 4
	goto FMRX_Tune
	.balign 4
	goto FMRX_Rssi
	.balign 4
	goto FMRX_SetVolume
	.balign 4
	goto FMRX_BeepPrepare
	.balign 4
	goto FMRX_Tap
	.balign 4
	goto WIRE_Start
	.balign 4
	goto WIRE_Stop
	.balign 4
	goto WIRE_On
	.balign 4
	goto WIRE_Count
	.balign 4
	goto WIRE_Filled
	.balign 4
	goto FMRX_PcmStart
	.balign 4
	goto FMRX_PcmPut
	.balign 4
	goto FMRX_PcmQueued
	.balign 4
	goto FMRX_PcmStop
	.balign 4
	goto APP_ModeSay
	.balign 4
	goto RADIO_Carrier
	.balign 4
	goto AUDIO_Start
	.balign 4
	goto AUDIO_Stop
	.balign 4
	goto AUDIO_On
	.balign 4
	goto MODULES_Head
	.balign 4
	goto MODULES_Row
	.balign 4
	goto SCAN_Active
	.balign 4
	goto SHELF_Free
	.balign 4
	goto TASKS_Mem
	.balign 4
	goto TASKS_Go
	.balign 4
	goto APP_FmKhz
	.balign 4
	goto APP_FmVolume
	.balign 4
	goto APP_SetFm
	.balign 4
	goto BCAST_ClockCheck
	.balign 4
	goto FMDIAG_Last
	.balign 4
	goto FMDIAG_Live
	.balign 4
	goto FMDIAG_Open
	.balign 4
	goto FMRX_Stereo
	.balign 4
	goto FMRX_ToneFill
	.balign 4
	goto FMRX_TooFast
	.balign 4
	goto RDS_CallSign
	.balign 4
	goto RDS_Info
	.balign 4
	goto RDS_Poll
	.balign 4
	goto RDS_PtyName
	.balign 4
	goto SYSTEM_SetTicksPerSec
	.balign 4
	goto UI_FmDraw
	.balign 4
	goto UI_RdsDraw
	.balign 4
	goto FMTX_Close
	.balign 4
	goto FMTX_Key
	.balign 4
	goto FMTX_Open
	.balign 4
	goto FMTX_RateHz
	.balign 4
	goto FMTX_Second
	.balign 4
	goto FMTX_SetAudio
	.balign 4
	goto FMTX_SetPower
	.balign 4
	goto FMTX_Tune
	.balign 4
	goto SYS_Feature
	.balign 4
	goto APP_TimerGet
	.balign 4
	goto BK4819_SetFrequency
	.balign 4
	goto RADIO_TxPitch
	.balign 4
	goto BT_HciSend
	.balign 4
	goto BT_ClassicLink
	.balign 4
	goto FMRX_Mirror
	.balign 4
	goto APP_AtBoot
/* a function this build leaves out: a module calling it gets 0 back */
	.section .text.api_none,"ax"
	.weak APPS_FormatMhz
APPS_FormatMhz:
	.weak APPS_PutInt
APPS_PutInt:
	.weak APP_AprsConf
APP_AprsConf:
	.weak APP_Channel
APP_Channel:
	.weak APP_ChannelMode
APP_ChannelMode:
	.weak APP_ChannelName
APP_ChannelName:
	.weak APP_CopySave
APP_CopySave:
	.weak APP_Heard
APP_Heard:
	.weak APP_HeardClear
APP_HeardClear:
	.weak APP_HoldSaves
APP_HoldSaves:
	.weak APP_OwnSide
APP_OwnSide:
	.weak APP_SetAprsConf
APP_SetAprsConf:
	.weak APP_SetChannelMode
APP_SetChannelMode:
	.weak APP_Side
APP_Side:
	.weak APP_Step
APP_Step:
	.weak APP_TuneChannel
APP_TuneChannel:
	.weak APP_TuneFreq
APP_TuneFreq:
	.weak APP_TxRefused
APP_TxRefused:
	.weak APP_Vfo
APP_Vfo:
	.weak AX25_BuildUi
AX25_BuildUi:
	.weak AX25_ParseCall
AX25_ParseCall:
	.weak AX25_ToText
AX25_ToText:
	.weak BATTERY_Millivolts
BATTERY_Millivolts:
	.weak BATTERY_Percent
BATTERY_Percent:
	.weak BATTERY_Raw
BATTERY_Raw:
	.weak BK4819_CssScanRead
BK4819_CssScanRead:
	.weak BK4819_CssScanStart
BK4819_CssScanStart:
	.weak BK4819_GetRSSI
BK4819_GetRSSI:
	.weak BK4819_ReadRegister
BK4819_ReadRegister:
	.weak BK4819_WriteRegister
BK4819_WriteRegister:
	.weak BTPAIR_Enter
BTPAIR_Enter:
	.weak BTPAIR_Key
BTPAIR_Key:
	.weak BTPAIR_Leave
BTPAIR_Leave:
	.weak BTPAIR_Tick
BTPAIR_Tick:
	.weak BT_Backend
BT_Backend:
	.weak BT_Caps
BT_Caps:
	.weak BT_GetAddress
BT_GetAddress:
	.weak BT_Init
BT_Init:
	.weak BT_IsAvailable
BT_IsAvailable:
	.weak BT_IsConnected
BT_IsConnected:
	.weak BT_LeAdvStart
BT_LeAdvStart:
	.weak BT_LeAdvStop
BT_LeAdvStop:
	.weak BT_LePoll
BT_LePoll:
	.weak BT_LeScanStart
BT_LeScanStart:
	.weak BT_LeScanStop
BT_LeScanStop:
	.weak BT_Send
BT_Send:
	.weak CALIB_Present
CALIB_Present:
	.weak CHANNEL_Load
CHANNEL_Load:
	.weak CHANNEL_Next
CHANNEL_Next:
	.weak CRASH_Restarted
CRASH_Restarted:
	.weak CRASH_Safe
CRASH_Safe:
	.weak FLASH_Read
FLASH_Read:
	.weak FSKRX_Poll
FSKRX_Poll:
	.weak FSKRX_Start
FSKRX_Start:
	.weak FSKRX_Stat
FSKRX_Stat:
	.weak FSKRX_Stop
FSKRX_Stop:
	.weak MON_BtReceive
MON_BtReceive:
	.weak MON_Event
MON_Event:
	.weak MON_Line
MON_Line:
	.weak MORSE_DecReset
MORSE_DecReset:
	.weak MORSE_DecTick
MORSE_DecTick:
	.weak MORSE_DecWpm
MORSE_DecWpm:
	.weak MORSE_SendStart
MORSE_SendStart:
	.weak MORSE_SendTick
MORSE_SendTick:
	.weak PROGRAM_BtReceive
PROGRAM_BtReceive:
	.weak PROGRAM_PollBt
PROGRAM_PollBt:
	.weak RADIO_Apply
RADIO_Apply:
	.weak RADIO_Beep
RADIO_Beep:
	.weak RADIO_CwKey
RADIO_CwKey:
	.weak RADIO_EndTx
RADIO_EndTx:
	.weak RADIO_ProbeBegin
RADIO_ProbeBegin:
	.weak RADIO_ProbeEnd
RADIO_ProbeEnd:
	.weak RADIO_ProbeLevel
RADIO_ProbeLevel:
	.weak RADIO_ProbeListen
RADIO_ProbeListen:
	.weak RADIO_ProbeRssi
RADIO_ProbeRssi:
	.weak RADIO_Rssi
RADIO_Rssi:
	.weak RADIO_SendAfsk
RADIO_SendAfsk:
	.weak RADIO_StartTx
RADIO_StartTx:
	.weak RADIO_State
RADIO_State:
	.weak RADIO_TxRefusal
RADIO_TxRefusal:
	.weak RADIO_TxTone
RADIO_TxTone:
	.weak RADIO_TxToneOff
RADIO_TxToneOff:
	.weak RADIO_TxToneSilence
RADIO_TxToneSilence:
	.weak SCRATCH_Get
SCRATCH_Get:
	.weak ST7735S_FillRect
ST7735S_FillRect:
	.weak SYSTEM_DelayMs
SYSTEM_DelayMs:
	.weak SYSTEM_DelayUs
SYSTEM_DelayUs:
	.weak SYSTEM_Ms
SYSTEM_Ms:
	.weak SYSTEM_Raw
SYSTEM_Raw:
	.weak SYSTEM_TicksPerSec
SYSTEM_TicksPerSec:
	.weak SYSTEM_WatchdogClear
SYSTEM_WatchdogClear:
	.weak TEXT_End
TEXT_End:
	.weak TEXT_Key
TEXT_Key:
	.weak TEXT_Line
TEXT_Line:
	.weak TEXT_ModeName
TEXT_ModeName:
	.weak TEXT_Start
TEXT_Start:
	.weak TONE_Format
TONE_Format:
	.weak TONE_FromCtcss
TONE_FromCtcss:
	.weak TONE_FromDcsWord
TONE_FromDcsWord:
	.weak TONE_Kind
TONE_Kind:
	.weak TXLOCK_Mode
TXLOCK_Mode:
	.weak TXLOCK_ModeName
TXLOCK_ModeName:
	.weak TXLOCK_Region
TXLOCK_Region:
	.weak TXLOCK_RegionName
TXLOCK_RegionName:
	.weak UI_FormatDec
UI_FormatDec:
	.weak UI_FormatFreq
UI_FormatFreq:
	.weak UI_FormatHex
UI_FormatHex:
	.weak UI_GameCell
UI_GameCell:
	.weak UI_GameFrame
UI_GameFrame:
	.weak UI_GameScore
UI_GameScore:
	.weak UI_InfoDraw
UI_InfoDraw:
	.weak UI_MenuDraw
UI_MenuDraw:
	.weak UI_MeterDraw
UI_MeterDraw:
	.weak UI_PrintPadded
UI_PrintPadded:
	.weak UI_PrintString
UI_PrintString:
	.weak UI_SpectrumBar
UI_SpectrumBar:
	.weak UI_SpectrumFrame
UI_SpectrumFrame:
	.weak UI_SpectrumPeak
UI_SpectrumPeak:
	.weak UI_TitleBar
UI_TitleBar:
	.weak UI_TitleRight
UI_TitleRight:
	.weak VERSION_Build
VERSION_Build:
	.weak RADIO_StepAt
RADIO_StepAt:
	.weak RADIO_StepN
RADIO_StepN:
	.weak FSKRX_Inverted
FSKRX_Inverted:
	.weak FSKRX_Raw
FSKRX_Raw:
	.weak FSKRX_SetSync
FSKRX_SetSync:
	.weak BTLE_Reports
BTLE_Reports:
	.weak ST7735S_SetWindow
ST7735S_SetWindow:
	.weak ST7735S_PushPixel
ST7735S_PushPixel:
	.weak ST7735S_End
ST7735S_End:
	.weak APP_TimerSet
APP_TimerSet:
	.weak EXTFLASH_Read
EXTFLASH_Read:
	.weak EXTFLASH_Program
EXTFLASH_Program:
	.weak BK4819_TakeFlags
BK4819_TakeFlags:
	.weak BT_AclSend
BT_AclSend:
	.weak NAME_Set
NAME_Set:
	.weak STORE_Put
STORE_Put:
	.weak ll_hci_create_conn
ll_hci_create_conn:
	.weak ll_hci_create_conn_cancel
ll_hci_create_conn_cancel:
	.weak ll_hci_disconnect
ll_hci_disconnect:
	.weak le_hci_send_acl_packet
le_hci_send_acl_packet:
	.weak APP_Malloc
APP_Malloc:
	.weak APP_Notify
APP_Notify:
	.weak APP_Background
APP_Background:
	.weak BT_Raw
BT_Raw:
	.weak free
free:
	.weak CRYPT_Sha256
CRYPT_Sha256:
	.weak CRYPT_Hmac
CRYPT_Hmac:
	.weak CRYPT_EdKey
CRYPT_EdKey:
	.weak CRYPT_EdSign
CRYPT_EdSign:
	.weak CRYPT_EdCheck
CRYPT_EdCheck:
	.weak CRYPT_X25519
CRYPT_X25519:
	.weak CRYPT_Seal
CRYPT_Seal:
	.weak CRYPT_Open
CRYPT_Open:
	.weak FMRX_Open
FMRX_Open:
	.weak FMRX_Close
FMRX_Close:
	.weak FMRX_Tune
FMRX_Tune:
	.weak FMRX_Rssi
FMRX_Rssi:
	.weak FMRX_SetVolume
FMRX_SetVolume:
	.weak FMRX_BeepPrepare
FMRX_BeepPrepare:
	.weak FMRX_Tap
FMRX_Tap:
	.weak WIRE_Start
WIRE_Start:
	.weak WIRE_Stop
WIRE_Stop:
	.weak WIRE_On
WIRE_On:
	.weak WIRE_Count
WIRE_Count:
	.weak WIRE_Filled
WIRE_Filled:
	.weak FMRX_PcmStart
FMRX_PcmStart:
	.weak FMRX_PcmPut
FMRX_PcmPut:
	.weak FMRX_PcmQueued
FMRX_PcmQueued:
	.weak FMRX_PcmStop
FMRX_PcmStop:
	.weak APP_ModeSay
APP_ModeSay:
	.weak RADIO_Carrier
RADIO_Carrier:
	.weak AUDIO_Start
AUDIO_Start:
	.weak AUDIO_Stop
AUDIO_Stop:
	.weak AUDIO_On
AUDIO_On:
	.weak MODULES_Head
MODULES_Head:
	.weak MODULES_Row
MODULES_Row:
	.weak SCAN_Active
SCAN_Active:
	.weak SHELF_Free
SHELF_Free:
	.weak TASKS_Mem
TASKS_Mem:
	.weak TASKS_Go
TASKS_Go:
	.weak APP_FmKhz
APP_FmKhz:
	.weak APP_FmVolume
APP_FmVolume:
	.weak APP_SetFm
APP_SetFm:
	.weak BCAST_ClockCheck
BCAST_ClockCheck:
	.weak FMDIAG_Last
FMDIAG_Last:
	.weak FMDIAG_Live
FMDIAG_Live:
	.weak FMDIAG_Open
FMDIAG_Open:
	.weak FMRX_Stereo
FMRX_Stereo:
	.weak FMRX_ToneFill
FMRX_ToneFill:
	.weak FMRX_TooFast
FMRX_TooFast:
	.weak RDS_CallSign
RDS_CallSign:
	.weak RDS_Info
RDS_Info:
	.weak RDS_Poll
RDS_Poll:
	.weak RDS_PtyName
RDS_PtyName:
	.weak SYSTEM_SetTicksPerSec
SYSTEM_SetTicksPerSec:
	.weak UI_FmDraw
UI_FmDraw:
	.weak UI_RdsDraw
UI_RdsDraw:
	.weak FMTX_Close
FMTX_Close:
	.weak FMTX_Key
FMTX_Key:
	.weak FMTX_Open
FMTX_Open:
	.weak FMTX_RateHz
FMTX_RateHz:
	.weak FMTX_Second
FMTX_Second:
	.weak FMTX_SetAudio
FMTX_SetAudio:
	.weak FMTX_SetPower
FMTX_SetPower:
	.weak FMTX_Tune
FMTX_Tune:
	.weak SYS_Feature
SYS_Feature:
	.weak APP_TimerGet
APP_TimerGet:
	.weak BK4819_SetFrequency
BK4819_SetFrequency:
	.weak RADIO_TxPitch
RADIO_TxPitch:
	.weak BT_HciSend
BT_HciSend:
	.weak BT_ClassicLink
BT_ClassicLink:
	.weak FMRX_Mirror
FMRX_Mirror:
	.weak APP_AtBoot
APP_AtBoot:
	r0 = 0
	rts
