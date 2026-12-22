// Generated SDK constants used by USER32, from Wine's public headers.
#pragma once
#include "../windefs.hpp"
#ifndef __MSABI_LONG
#define __MSABI_LONG(x) x
#endif
#ifndef BDR_INNER
#define BDR_INNER 0x000c
#endif
#ifndef BDR_OUTER
#define BDR_OUTER 0x0003
#endif
#ifndef BDR_RAISEDINNER
#define BDR_RAISEDINNER 0x0004
#endif
#ifndef BDR_RAISEDOUTER
#define BDR_RAISEDOUTER 0x0001
#endif
#ifndef BDR_SUNKENINNER
#define BDR_SUNKENINNER 0x0008
#endif
#ifndef BDR_SUNKENOUTER
#define BDR_SUNKENOUTER 0x0002
#endif
#ifndef BF_ADJUST
#define BF_ADJUST 0x2000  /* Calculate the space left over */
#endif
#ifndef BF_BOTTOM
#define BF_BOTTOM 0x0008
#endif
#ifndef BF_DIAGONAL
#define BF_DIAGONAL 0x0010
#endif
#ifndef BF_LEFT
#define BF_LEFT 0x0001
#endif
#ifndef BF_MIDDLE
#define BF_MIDDLE 0x0800  /* Fill in the middle */
#endif
#ifndef BF_MONO
#define BF_MONO 0x8000  /* For monochrome borders */
#endif
#ifndef BF_RECT
#define BF_RECT (BF_LEFT | BF_TOP | BF_RIGHT | BF_BOTTOM)
#endif
#ifndef BF_RIGHT
#define BF_RIGHT 0x0004
#endif
#ifndef BF_SOFT
#define BF_SOFT 0x1000  /* For softer buttons */
#endif
#ifndef BF_TOP
#define BF_TOP 0x0002
#endif
#ifndef BS_3STATE
#define BS_3STATE __MSABI_LONG(0x00000005)
#endif
#ifndef BS_AUTO3STATE
#define BS_AUTO3STATE __MSABI_LONG(0x00000006)
#endif
#ifndef BS_AUTOCHECKBOX
#define BS_AUTOCHECKBOX __MSABI_LONG(0x00000003)
#endif
#ifndef BS_AUTORADIOBUTTON
#define BS_AUTORADIOBUTTON __MSABI_LONG(0x00000009)
#endif
#ifndef BS_BITMAP
#define BS_BITMAP __MSABI_LONG(0x00000080)
#endif
#ifndef BS_CHECKBOX
#define BS_CHECKBOX __MSABI_LONG(0x00000002)
#endif
#ifndef BS_DEFPUSHBUTTON
#define BS_DEFPUSHBUTTON __MSABI_LONG(0x00000001)
#endif
#ifndef BS_GROUPBOX
#define BS_GROUPBOX __MSABI_LONG(0x00000007)
#endif
#ifndef BS_ICON
#define BS_ICON __MSABI_LONG(0x00000040)
#endif
#ifndef BS_NOTIFY
#define BS_NOTIFY __MSABI_LONG(0x00004000)
#endif
#ifndef BS_OWNERDRAW
#define BS_OWNERDRAW __MSABI_LONG(0x0000000B)
#endif
#ifndef BS_PUSHBUTTON
#define BS_PUSHBUTTON __MSABI_LONG(0x00000000)
#endif
#ifndef BS_RADIOBUTTON
#define BS_RADIOBUTTON __MSABI_LONG(0x00000004)
#endif
#ifndef BS_USERBUTTON
#define BS_USERBUTTON __MSABI_LONG(0x00000008)
#endif
#ifndef CB_ADDSTRING
#define CB_ADDSTRING 0x0143
#endif
#ifndef CB_DELETESTRING
#define CB_DELETESTRING 0x0144
#endif
#ifndef CB_ERR
#define CB_ERR (-1)
#endif
#ifndef CB_FINDSTRING
#define CB_FINDSTRING 0x014c
#endif
#ifndef CB_FINDSTRINGEXACT
#define CB_FINDSTRINGEXACT 0x0158
#endif
#ifndef CB_GETCOMBOBOXINFO
#define CB_GETCOMBOBOXINFO 0x0164
#endif
#ifndef CB_GETCOUNT
#define CB_GETCOUNT 0x0146
#endif
#ifndef CB_GETCURSEL
#define CB_GETCURSEL 0x0147
#endif
#ifndef CB_GETDROPPEDCONTROLRECT
#define CB_GETDROPPEDCONTROLRECT 0x0152
#endif
#ifndef CB_GETDROPPEDSTATE
#define CB_GETDROPPEDSTATE 0x0157
#endif
#ifndef CB_GETDROPPEDWIDTH
#define CB_GETDROPPEDWIDTH 0x015f
#endif
#ifndef CB_GETEDITSEL
#define CB_GETEDITSEL 0x0140
#endif
#ifndef CB_GETITEMDATA
#define CB_GETITEMDATA 0x0150
#endif
#ifndef CB_GETITEMHEIGHT
#define CB_GETITEMHEIGHT 0x0154
#endif
#ifndef CB_GETLBTEXT
#define CB_GETLBTEXT 0x0148
#endif
#ifndef CB_GETLBTEXTLEN
#define CB_GETLBTEXTLEN 0x0149
#endif
#ifndef CB_INSERTSTRING
#define CB_INSERTSTRING 0x014a
#endif
#ifndef CB_RESETCONTENT
#define CB_RESETCONTENT 0x014b
#endif
#ifndef CB_SELECTSTRING
#define CB_SELECTSTRING 0x014d
#endif
#ifndef CB_SETCURSEL
#define CB_SETCURSEL 0x014e
#endif
#ifndef CB_SETDROPPEDWIDTH
#define CB_SETDROPPEDWIDTH 0x0160
#endif
#ifndef CB_SETITEMDATA
#define CB_SETITEMDATA 0x0151
#endif
#ifndef CB_SETITEMHEIGHT
#define CB_SETITEMHEIGHT 0x0153
#endif
#ifndef CB_SHOWDROPDOWN
#define CB_SHOWDROPDOWN 0x014f
#endif
#ifndef COLOR_3DDKSHADOW
#define COLOR_3DDKSHADOW 21
#endif
#ifndef COLOR_3DLIGHT
#define COLOR_3DLIGHT 22
#endif
#ifndef COLOR_ACTIVEBORDER
#define COLOR_ACTIVEBORDER 10
#endif
#ifndef COLOR_BTNFACE
#define COLOR_BTNFACE 15
#endif
#ifndef COLOR_BTNHIGHLIGHT
#define COLOR_BTNHIGHLIGHT 20
#endif
#ifndef COLOR_BTNSHADOW
#define COLOR_BTNSHADOW 16
#endif
#ifndef COLOR_WINDOW
#define COLOR_WINDOW 5
#endif
#ifndef COLOR_WINDOWFRAME
#define COLOR_WINDOWFRAME 6
#endif
#ifndef DFCS_BUTTONPUSH
#define DFCS_BUTTONPUSH 0x0010
#endif
#ifndef DFCS_CAPTIONCLOSE
#define DFCS_CAPTIONCLOSE 0x0000
#endif
#ifndef DFCS_CAPTIONMAX
#define DFCS_CAPTIONMAX 0x0002
#endif
#ifndef DFCS_CAPTIONMIN
#define DFCS_CAPTIONMIN 0x0001
#endif
#ifndef DFCS_CAPTIONRESTORE
#define DFCS_CAPTIONRESTORE 0x0003
#endif
#ifndef DFCS_CHECKED
#define DFCS_CHECKED 0x0400
#endif
#ifndef DFCS_FLAT
#define DFCS_FLAT 0x4000
#endif
#ifndef DFCS_MENUBULLET
#define DFCS_MENUBULLET 0x0002
#endif
#ifndef DFCS_MENUCHECK
#define DFCS_MENUCHECK 0x0001
#endif
#ifndef DFCS_MONO
#define DFCS_MONO 0x8000
#endif
#ifndef DFCS_PUSHED
#define DFCS_PUSHED 0x0200
#endif
#ifndef DFCS_SCROLLCOMBOBOX
#define DFCS_SCROLLCOMBOBOX 0x0005
#endif
#ifndef DFCS_SCROLLDOWN
#define DFCS_SCROLLDOWN 0x0001
#endif
#ifndef DFCS_SCROLLLEFT
#define DFCS_SCROLLLEFT 0x0002
#endif
#ifndef DFCS_SCROLLRIGHT
#define DFCS_SCROLLRIGHT 0x0003
#endif
#ifndef DFCS_SCROLLSIZEGRIP
#define DFCS_SCROLLSIZEGRIP 0x0008
#endif
#ifndef DFCS_SCROLLSIZEGRIPRIGHT
#define DFCS_SCROLLSIZEGRIPRIGHT 0x0010
#endif
#ifndef DFCS_SCROLLUP
#define DFCS_SCROLLUP 0x0000
#endif
#ifndef DFC_BUTTON
#define DFC_BUTTON 4
#endif
#ifndef DFC_CAPTION
#define DFC_CAPTION 1
#endif
#ifndef DFC_MENU
#define DFC_MENU 2
#endif
#ifndef DFC_SCROLL
#define DFC_SCROLL 3
#endif
#ifndef DLGC_BUTTON
#define DLGC_BUTTON 0x2000
#endif
#ifndef DLGC_DEFPUSHBUTTON
#define DLGC_DEFPUSHBUTTON 0x0010
#endif
#ifndef DLGC_HASSETSEL
#define DLGC_HASSETSEL 0x0008
#endif
#ifndef DLGC_RADIOBUTTON
#define DLGC_RADIOBUTTON 0x0040
#endif
#ifndef DLGC_STATIC
#define DLGC_STATIC 0x0100
#endif
#ifndef DLGC_UNDEFPUSHBUTTON
#define DLGC_UNDEFPUSHBUTTON 0x0020
#endif
#ifndef DLGC_WANTALLKEYS
#define DLGC_WANTALLKEYS 0x0004
#endif
#ifndef DLGC_WANTARROWS
#define DLGC_WANTARROWS 0x0001
#endif
#ifndef DLGC_WANTCHARS
#define DLGC_WANTCHARS 0x0080
#endif
#ifndef DT_CENTER
#define DT_CENTER 0x00000001
#endif
#ifndef DT_END_ELLIPSIS
#define DT_END_ELLIPSIS 0x00008000
#endif
#ifndef DT_LEFT
#define DT_LEFT 0x00000000
#endif
#ifndef DT_NOCLIP
#define DT_NOCLIP 0x00000100
#endif
#ifndef DT_NOPREFIX
#define DT_NOPREFIX 0x00000800
#endif
#ifndef DT_RIGHT
#define DT_RIGHT 0x00000002
#endif
#ifndef DT_SINGLELINE
#define DT_SINGLELINE 0x00000020
#endif
#ifndef DT_VCENTER
#define DT_VCENTER 0x00000004
#endif
#ifndef DT_WORDBREAK
#define DT_WORDBREAK 0x00000010
#endif
#ifndef DWLP_DLGPROC
#define DWLP_DLGPROC DWLP_MSGRESULT + sizeof(LRESULT)
#endif
#ifndef DWLP_MSGRESULT
#define DWLP_MSGRESULT 0
#endif
#ifndef EDGE_RAISED
#define EDGE_RAISED (BDR_RAISEDOUTER | BDR_RAISEDINNER)
#endif
#ifndef EDGE_SUNKEN
#define EDGE_SUNKEN (BDR_SUNKENOUTER | BDR_SUNKENINNER)
#endif
#ifndef ERROR_ACCESS_DENIED
#define ERROR_ACCESS_DENIED 5
#endif
#ifndef ERROR_CLASS_DOES_NOT_EXIST
#define ERROR_CLASS_DOES_NOT_EXIST 1411
#endif
#ifndef ERROR_CLASS_HAS_WINDOWS
#define ERROR_CLASS_HAS_WINDOWS 1412
#endif
#ifndef ERROR_CLIPBOARD_NOT_OPEN
#define ERROR_CLIPBOARD_NOT_OPEN 1418
#endif
#ifndef ERROR_FILE_NOT_FOUND
#define ERROR_FILE_NOT_FOUND 2
#endif
#ifndef ERROR_GLOBAL_ONLY_HOOK
#define ERROR_GLOBAL_ONLY_HOOK 1429
#endif
#ifndef ERROR_HOOK_NEEDS_HMOD
#define ERROR_HOOK_NEEDS_HMOD 1428
#endif
#ifndef ERROR_INSUFFICIENT_BUFFER
#define ERROR_INSUFFICIENT_BUFFER 122
#endif
#ifndef ERROR_INVALID_CURSOR_HANDLE
#define ERROR_INVALID_CURSOR_HANDLE 1402
#endif
#ifndef ERROR_INVALID_DATA
#define ERROR_INVALID_DATA 13
#endif
#ifndef ERROR_INVALID_FILTER_PROC
#define ERROR_INVALID_FILTER_PROC 1427
#endif
#ifndef ERROR_INVALID_HANDLE
#define ERROR_INVALID_HANDLE 6
#endif
#ifndef ERROR_INVALID_HOOK_FILTER
#define ERROR_INVALID_HOOK_FILTER 1426
#endif
#ifndef ERROR_INVALID_HOOK_HANDLE
#define ERROR_INVALID_HOOK_HANDLE 1404
#endif
#ifndef ERROR_INVALID_INDEX
#define ERROR_INVALID_INDEX 1413
#endif
#ifndef ERROR_INVALID_MENU_HANDLE
#define ERROR_INVALID_MENU_HANDLE 1401
#endif
#ifndef ERROR_INVALID_NAME
#define ERROR_INVALID_NAME 123
#endif
#ifndef ERROR_INVALID_PARAMETER
#define ERROR_INVALID_PARAMETER 87
#endif
#ifndef ERROR_INVALID_THREAD_ID
#define ERROR_INVALID_THREAD_ID 1444
#endif
#ifndef ERROR_INVALID_WINDOW_HANDLE
#define ERROR_INVALID_WINDOW_HANDLE 1400
#endif
#ifndef ERROR_MESSAGE_SYNC_ONLY
#define ERROR_MESSAGE_SYNC_ONLY 1159
#endif
#ifndef ERROR_NOACCESS
#define ERROR_NOACCESS 998
#endif
#ifndef ERROR_NOT_ENOUGH_MEMORY
#define ERROR_NOT_ENOUGH_MEMORY 8
#endif
#ifndef ERROR_POPUP_ALREADY_ACTIVE
#define ERROR_POPUP_ALREADY_ACTIVE 1446
#endif
#ifndef ERROR_SERVICE_SPECIFIC_ERROR
#define ERROR_SERVICE_SPECIFIC_ERROR 1066
#endif
#ifndef ES_AUTOHSCROLL
#define ES_AUTOHSCROLL __MSABI_LONG(0x00000080)
#endif
#ifndef ES_MULTILINE
#define ES_MULTILINE __MSABI_LONG(0x00000004)
#endif
#ifndef ES_PASSWORD
#define ES_PASSWORD __MSABI_LONG(0x00000020)
#endif
#ifndef ES_READONLY
#define ES_READONLY __MSABI_LONG(0x00000800)
#endif
#ifndef ES_WANTRETURN
#define ES_WANTRETURN __MSABI_LONG(0x00001000)
#endif
#ifndef GA_PARENT
#define GA_PARENT 1
#endif
#ifndef GA_ROOT
#define GA_ROOT 2
#endif
#ifndef GA_ROOTOWNER
#define GA_ROOTOWNER 3
#endif
#ifndef GWLP_HWNDPARENT
#define GWLP_HWNDPARENT (-8)
#endif
#ifndef GWLP_USERDATA
#define GWLP_USERDATA (-21)
#endif
#ifndef GWLP_WNDPROC
#define GWLP_WNDPROC (-4)
#endif
#ifndef GWL_EXSTYLE
#define GWL_EXSTYLE (-20)
#endif
#ifndef GWL_HINSTANCE
#define GWL_HINSTANCE (-6)
#endif
#ifndef GWL_ID
#define GWL_ID (-12)
#endif
#ifndef GWL_STYLE
#define GWL_STYLE (-16)
#endif
#ifndef GWL_USERDATA
#define GWL_USERDATA (-21)
#endif
#ifndef GWL_WNDPROC
#define GWL_WNDPROC (-4)
#endif
#ifndef GW_CHILD
#define GW_CHILD 5
#endif
#ifndef GW_HWNDFIRST
#define GW_HWNDFIRST 0
#endif
#ifndef GW_HWNDLAST
#define GW_HWNDLAST 1
#endif
#ifndef GW_HWNDNEXT
#define GW_HWNDNEXT 2
#endif
#ifndef GW_HWNDPREV
#define GW_HWNDPREV 3
#endif
#ifndef GW_OWNER
#define GW_OWNER 4
#endif
#ifndef HTBORDER
#define HTBORDER 18
#endif
#ifndef HTBOTTOM
#define HTBOTTOM 15
#endif
#ifndef HTBOTTOMLEFT
#define HTBOTTOMLEFT 16
#endif
#ifndef HTBOTTOMRIGHT
#define HTBOTTOMRIGHT 17
#endif
#ifndef HTCAPTION
#define HTCAPTION 2
#endif
#ifndef HTCLIENT
#define HTCLIENT 1
#endif
#ifndef HTLEFT
#define HTLEFT 10
#endif
#ifndef HTMENU
#define HTMENU 5
#endif
#ifndef HTNOWHERE
#define HTNOWHERE 0
#endif
#ifndef HTRIGHT
#define HTRIGHT 11
#endif
#ifndef HTTOP
#define HTTOP 12
#endif
#ifndef HTTOPLEFT
#define HTTOPLEFT 13
#endif
#ifndef HTTOPRIGHT
#define HTTOPRIGHT 14
#endif
#ifndef HTTRANSPARENT
#define HTTRANSPARENT (-1)
#endif
#ifndef IDCANCEL
#define IDCANCEL 2
#endif
#ifndef IDC_ARROW
#define IDC_ARROW MAKEINTRESOURCE(32512)
#endif
#ifndef IDI_APPLICATION
#define IDI_APPLICATION MAKEINTRESOURCE(32512)
#endif
#ifndef IDI_ASTERISK
#define IDI_ASTERISK MAKEINTRESOURCE(32516)
#endif
#ifndef IDI_EXCLAMATION
#define IDI_EXCLAMATION MAKEINTRESOURCE(32515)
#endif
#ifndef IDI_HAND
#define IDI_HAND MAKEINTRESOURCE(32513)
#endif
#ifndef IDI_QUESTION
#define IDI_QUESTION MAKEINTRESOURCE(32514)
#endif
#ifndef IDOK
#define IDOK 1
#endif
#ifndef LB_ADDSTRING
#define LB_ADDSTRING 0x0180
#endif
#ifndef LB_DELETESTRING
#define LB_DELETESTRING 0x0182
#endif
#ifndef LB_ERR
#define LB_ERR (-1)
#endif
#ifndef LB_FINDSTRING
#define LB_FINDSTRING 0x018f
#endif
#ifndef LB_FINDSTRINGEXACT
#define LB_FINDSTRINGEXACT 0x01a2
#endif
#ifndef LB_GETCARETINDEX
#define LB_GETCARETINDEX 0x019f
#endif
#ifndef LB_GETCOUNT
#define LB_GETCOUNT 0x018b
#endif
#ifndef LB_GETCURSEL
#define LB_GETCURSEL 0x0188
#endif
#ifndef LB_GETITEMDATA
#define LB_GETITEMDATA 0x0199
#endif
#ifndef LB_GETITEMHEIGHT
#define LB_GETITEMHEIGHT 0x01a1
#endif
#ifndef LB_GETITEMRECT
#define LB_GETITEMRECT 0x0198
#endif
#ifndef LB_GETLISTBOXINFO
#define LB_GETLISTBOXINFO 0x01b2
#endif
#ifndef LB_GETTEXT
#define LB_GETTEXT 0x0189
#endif
#ifndef LB_GETTEXTLEN
#define LB_GETTEXTLEN 0x018a
#endif
#ifndef LB_GETTOPINDEX
#define LB_GETTOPINDEX 0x018e
#endif
#ifndef LB_INSERTSTRING
#define LB_INSERTSTRING 0x0181
#endif
#ifndef LB_RESETCONTENT
#define LB_RESETCONTENT 0x0184
#endif
#ifndef LB_SELECTSTRING
#define LB_SELECTSTRING 0x018c
#endif
#ifndef LB_SETCARETINDEX
#define LB_SETCARETINDEX 0x019e
#endif
#ifndef LB_SETCOUNT
#define LB_SETCOUNT 0x01a7
#endif
#ifndef LB_SETCURSEL
#define LB_SETCURSEL 0x0186
#endif
#ifndef LB_SETITEMDATA
#define LB_SETITEMDATA 0x019a
#endif
#ifndef LB_SETITEMHEIGHT
#define LB_SETITEMHEIGHT 0x01a0
#endif
#ifndef LB_SETSEL
#define LB_SETSEL 0x0185
#endif
#ifndef LB_SETTOPINDEX
#define LB_SETTOPINDEX 0x0197
#endif
#ifndef MAKEINTRESOURCE
#define MAKEINTRESOURCE WINELIB_NAME_AW(MAKEINTRESOURCE)
#endif
#ifndef MFS_CHECKED
#define MFS_CHECKED MF_CHECKED
#endif
#ifndef MFS_DISABLED
#define MFS_DISABLED MFS_GRAYED
#endif
#ifndef MFS_GRAYED
#define MFS_GRAYED __MSABI_LONG(0x00000003)
#endif
#ifndef MFT_BITMAP
#define MFT_BITMAP MF_BITMAP
#endif
#ifndef MFT_OWNERDRAW
#define MFT_OWNERDRAW MF_OWNERDRAW
#endif
#ifndef MFT_RADIOCHECK
#define MFT_RADIOCHECK __MSABI_LONG(0x00000200)
#endif
#ifndef MFT_SEPARATOR
#define MFT_SEPARATOR MF_SEPARATOR
#endif
#ifndef MF_BITMAP
#define MF_BITMAP __MSABI_LONG(0x00000004)
#endif
#ifndef MF_BYCOMMAND
#define MF_BYCOMMAND __MSABI_LONG(0x00000000)
#endif
#ifndef MF_BYPOSITION
#define MF_BYPOSITION __MSABI_LONG(0x00000400)
#endif
#ifndef MF_CHECKED
#define MF_CHECKED __MSABI_LONG(0x00000008)
#endif
#ifndef MF_DEFAULT
#define MF_DEFAULT __MSABI_LONG(0x00001000)
#endif
#ifndef MF_DISABLED
#define MF_DISABLED __MSABI_LONG(0x00000002)
#endif
#ifndef MF_END
#define MF_END __MSABI_LONG(0x00000080)
#endif
#ifndef MF_GRAYED
#define MF_GRAYED __MSABI_LONG(0x00000001)
#endif
#ifndef MF_HILITE
#define MF_HILITE __MSABI_LONG(0x00000080)
#endif
#ifndef MF_OWNERDRAW
#define MF_OWNERDRAW __MSABI_LONG(0x00000100)
#endif
#ifndef MF_POPUP
#define MF_POPUP __MSABI_LONG(0x00000010)
#endif
#ifndef MF_SEPARATOR
#define MF_SEPARATOR __MSABI_LONG(0x00000800)
#endif
#ifndef MF_SYSMENU
#define MF_SYSMENU __MSABI_LONG(0x00002000)
#endif
#ifndef MIIM_BITMAP
#define MIIM_BITMAP 0x00000080
#endif
#ifndef MIIM_CHECKMARKS
#define MIIM_CHECKMARKS 0x00000008
#endif
#ifndef MIIM_DATA
#define MIIM_DATA 0x00000020
#endif
#ifndef MIIM_FTYPE
#define MIIM_FTYPE 0x00000100
#endif
#ifndef MIIM_ID
#define MIIM_ID 0x00000002
#endif
#ifndef MIIM_STATE
#define MIIM_STATE 0x00000001
#endif
#ifndef MIIM_STRING
#define MIIM_STRING 0x00000040
#endif
#ifndef MIIM_SUBMENU
#define MIIM_SUBMENU 0x00000004
#endif
#ifndef MIIM_TYPE
#define MIIM_TYPE 0x00000010
#endif
#ifndef QS_ALLPOSTMESSAGE
#define QS_ALLPOSTMESSAGE 0x0100
#endif
#ifndef QS_KEY
#define QS_KEY 0x0001
#endif
#ifndef QS_MOUSEBUTTON
#define QS_MOUSEBUTTON 0x0004
#endif
#ifndef QS_MOUSEMOVE
#define QS_MOUSEMOVE 0x0002
#endif
#ifndef QS_PAINT
#define QS_PAINT 0x0020
#endif
#ifndef QS_POSTMESSAGE
#define QS_POSTMESSAGE 0x0008
#endif
#ifndef QS_SENDMESSAGE
#define QS_SENDMESSAGE 0x0040
#endif
#ifndef QS_TIMER
#define QS_TIMER 0x0010
#endif
#ifndef SC_CLOSE
#define SC_CLOSE 0xf060
#endif
#ifndef SC_KEYMENU
#define SC_KEYMENU 0xf100
#endif
#ifndef SC_MAXIMIZE
#define SC_MAXIMIZE 0xf030
#endif
#ifndef SC_MINIMIZE
#define SC_MINIMIZE 0xf020
#endif
#ifndef SC_RESTORE
#define SC_RESTORE 0xf120
#endif
#ifndef SC_TASKLIST
#define SC_TASKLIST 0xf130
#endif
#ifndef SM_ARRANGE
#define SM_ARRANGE 56
#endif
#ifndef SM_CLEANBOOT
#define SM_CLEANBOOT 67
#endif
#ifndef SM_CMONITORS
#define SM_CMONITORS 80
#endif
#ifndef SM_CMOUSEBUTTONS
#define SM_CMOUSEBUTTONS 43
#endif
#ifndef SM_CXBORDER
#define SM_CXBORDER 5
#endif
#ifndef SM_CXCURSOR
#define SM_CXCURSOR 13
#endif
#ifndef SM_CXDLGFRAME
#define SM_CXDLGFRAME 7
#endif
#ifndef SM_CXDOUBLECLK
#define SM_CXDOUBLECLK 36
#endif
#ifndef SM_CXDRAG
#define SM_CXDRAG 68
#endif
#ifndef SM_CXEDGE
#define SM_CXEDGE 45
#endif
#ifndef SM_CXFIXEDFRAME
#define SM_CXFIXEDFRAME SM_CXDLGFRAME
#endif
#ifndef SM_CXFOCUSBORDER
#define SM_CXFOCUSBORDER 83
#endif
#ifndef SM_CXFRAME
#define SM_CXFRAME 32
#endif
#ifndef SM_CXFULLSCREEN
#define SM_CXFULLSCREEN 16
#endif
#ifndef SM_CXHSCROLL
#define SM_CXHSCROLL 21
#endif
#ifndef SM_CXHTHUMB
#define SM_CXHTHUMB 10
#endif
#ifndef SM_CXICON
#define SM_CXICON 11
#endif
#ifndef SM_CXICONSPACING
#define SM_CXICONSPACING 38
#endif
#ifndef SM_CXMAXIMIZED
#define SM_CXMAXIMIZED 61
#endif
#ifndef SM_CXMAXTRACK
#define SM_CXMAXTRACK 59
#endif
#ifndef SM_CXMENUCHECK
#define SM_CXMENUCHECK 71
#endif
#ifndef SM_CXMENUSIZE
#define SM_CXMENUSIZE 54
#endif
#ifndef SM_CXMIN
#define SM_CXMIN 28
#endif
#ifndef SM_CXMINIMIZED
#define SM_CXMINIMIZED 57
#endif
#ifndef SM_CXMINSPACING
#define SM_CXMINSPACING 47
#endif
#ifndef SM_CXMINTRACK
#define SM_CXMINTRACK 34
#endif
#ifndef SM_CXSCREEN
#define SM_CXSCREEN 0
#endif
#ifndef SM_CXSIZE
#define SM_CXSIZE 30
#endif
#ifndef SM_CXSIZEFRAME
#define SM_CXSIZEFRAME SM_CXFRAME
#endif
#ifndef SM_CXSMICON
#define SM_CXSMICON 49
#endif
#ifndef SM_CXSMSIZE
#define SM_CXSMSIZE 52
#endif
#ifndef SM_CXVIRTUALSCREEN
#define SM_CXVIRTUALSCREEN 78
#endif
#ifndef SM_CXVSCROLL
#define SM_CXVSCROLL 2
#endif
#ifndef SM_CYBORDER
#define SM_CYBORDER 6
#endif
#ifndef SM_CYCAPTION
#define SM_CYCAPTION 4
#endif
#ifndef SM_CYCURSOR
#define SM_CYCURSOR 14
#endif
#ifndef SM_CYDLGFRAME
#define SM_CYDLGFRAME 8
#endif
#ifndef SM_CYDOUBLECLK
#define SM_CYDOUBLECLK 37
#endif
#ifndef SM_CYDRAG
#define SM_CYDRAG 69
#endif
#ifndef SM_CYEDGE
#define SM_CYEDGE 46
#endif
#ifndef SM_CYFOCUSBORDER
#define SM_CYFOCUSBORDER 84
#endif
#ifndef SM_CYFRAME
#define SM_CYFRAME 33
#endif
#ifndef SM_CYFULLSCREEN
#define SM_CYFULLSCREEN 17
#endif
#ifndef SM_CYHSCROLL
#define SM_CYHSCROLL 3
#endif
#ifndef SM_CYICON
#define SM_CYICON 12
#endif
#ifndef SM_CYICONSPACING
#define SM_CYICONSPACING 39
#endif
#ifndef SM_CYKANJIWINDOW
#define SM_CYKANJIWINDOW 18
#endif
#ifndef SM_CYMAXIMIZED
#define SM_CYMAXIMIZED 62
#endif
#ifndef SM_CYMAXTRACK
#define SM_CYMAXTRACK 60
#endif
#ifndef SM_CYMENU
#define SM_CYMENU 15
#endif
#ifndef SM_CYMENUCHECK
#define SM_CYMENUCHECK 72
#endif
#ifndef SM_CYMENUSIZE
#define SM_CYMENUSIZE 55
#endif
#ifndef SM_CYMIN
#define SM_CYMIN 29
#endif
#ifndef SM_CYMINIMIZED
#define SM_CYMINIMIZED 58
#endif
#ifndef SM_CYMINSPACING
#define SM_CYMINSPACING 48
#endif
#ifndef SM_CYMINTRACK
#define SM_CYMINTRACK 35
#endif
#ifndef SM_CYSCREEN
#define SM_CYSCREEN 1
#endif
#ifndef SM_CYSIZE
#define SM_CYSIZE 31
#endif
#ifndef SM_CYSMCAPTION
#define SM_CYSMCAPTION 51
#endif
#ifndef SM_CYSMICON
#define SM_CYSMICON 50
#endif
#ifndef SM_CYSMSIZE
#define SM_CYSMSIZE 53
#endif
#ifndef SM_CYVIRTUALSCREEN
#define SM_CYVIRTUALSCREEN 79
#endif
#ifndef SM_CYVSCROLL
#define SM_CYVSCROLL 20
#endif
#ifndef SM_CYVTHUMB
#define SM_CYVTHUMB 9
#endif
#ifndef SM_DBCSENABLED
#define SM_DBCSENABLED 42
#endif
#ifndef SM_DEBUG
#define SM_DEBUG 22
#endif
#ifndef SM_IMMENABLED
#define SM_IMMENABLED 82
#endif
#ifndef SM_MEDIACENTER
#define SM_MEDIACENTER 87
#endif
#ifndef SM_MENUDROPALIGNMENT
#define SM_MENUDROPALIGNMENT 40
#endif
#ifndef SM_MIDEASTENABLED
#define SM_MIDEASTENABLED 74
#endif
#ifndef SM_MOUSEPRESENT
#define SM_MOUSEPRESENT 19
#endif
#ifndef SM_MOUSEWHEELPRESENT
#define SM_MOUSEWHEELPRESENT 75
#endif
#ifndef SM_NETWORK
#define SM_NETWORK 63
#endif
#ifndef SM_PENWINDOWS
#define SM_PENWINDOWS 41
#endif
#ifndef SM_REMOTESESSION
#define SM_REMOTESESSION 0x1000
#endif
#ifndef SM_SAMEDISPLAYFORMAT
#define SM_SAMEDISPLAYFORMAT 81
#endif
#ifndef SM_SECURE
#define SM_SECURE 44
#endif
#ifndef SM_SHOWSOUNDS
#define SM_SHOWSOUNDS 70
#endif
#ifndef SM_SLOWMACHINE
#define SM_SLOWMACHINE 73
#endif
#ifndef SM_SWAPBUTTON
#define SM_SWAPBUTTON 23
#endif
#ifndef SM_TABLETPC
#define SM_TABLETPC 86
#endif
#ifndef SM_XVIRTUALSCREEN
#define SM_XVIRTUALSCREEN 76
#endif
#ifndef SM_YVIRTUALSCREEN
#define SM_YVIRTUALSCREEN 77
#endif
#ifndef SS_BITMAP
#define SS_BITMAP __MSABI_LONG(0x0000000E)
#endif
#ifndef SS_CENTERIMAGE
#define SS_CENTERIMAGE __MSABI_LONG(0x00000200)
#endif
#ifndef SS_ICON
#define SS_ICON __MSABI_LONG(0x00000003)
#endif
#ifndef SS_NOPREFIX
#define SS_NOPREFIX __MSABI_LONG(0x00000080)
#endif
#ifndef SS_NOTIFY
#define SS_NOTIFY __MSABI_LONG(0x00000100)
#endif
#ifndef SS_REALSIZECONTROL
#define SS_REALSIZECONTROL __MSABI_LONG(0x00000040)
#endif
#ifndef SWP_DEFERERASE
#define SWP_DEFERERASE 0x2000
#endif
#ifndef SWP_FRAMECHANGED
#define SWP_FRAMECHANGED 0x0020  /* The frame changed: send WM_NCCALCSIZE */
#endif
#ifndef SWP_HIDEWINDOW
#define SWP_HIDEWINDOW 0x0080
#endif
#ifndef SWP_NOACTIVATE
#define SWP_NOACTIVATE 0x0010
#endif
#ifndef SWP_NOCLIENTMOVE
#define SWP_NOCLIENTMOVE 0x1000
#endif
#ifndef SWP_NOCLIENTSIZE
#define SWP_NOCLIENTSIZE 0x0800
#endif
#ifndef SWP_NOCOPYBITS
#define SWP_NOCOPYBITS 0x0100
#endif
#ifndef SWP_NOMOVE
#define SWP_NOMOVE 0x0002
#endif
#ifndef SWP_NOREDRAW
#define SWP_NOREDRAW 0x0008
#endif
#ifndef SWP_NOSENDCHANGING
#define SWP_NOSENDCHANGING 0x0400
#endif
#ifndef SWP_NOSIZE
#define SWP_NOSIZE 0x0001
#endif
#ifndef SWP_NOZORDER
#define SWP_NOZORDER 0x0004
#endif
#ifndef SWP_SHOWWINDOW
#define SWP_SHOWWINDOW 0x0040
#endif
#ifndef SWP_STATECHANGED
#define SWP_STATECHANGED 0x8000
#endif
#ifndef SW_ERASE
#define SW_ERASE 0x0004
#endif
#ifndef SW_HIDE
#define SW_HIDE 0
#endif
#ifndef SW_INVALIDATE
#define SW_INVALIDATE 0x0002
#endif
#ifndef SW_MAXIMIZE
#define SW_MAXIMIZE SW_SHOWMAXIMIZED
#endif
#ifndef SW_MINIMIZE
#define SW_MINIMIZE 6
#endif
#ifndef SW_NORMALNA
#define SW_NORMALNA 0xCC /* Undocumented. Flag in MinMaximize */
#endif
#ifndef SW_RESTORE
#define SW_RESTORE 9
#endif
#ifndef SW_SHOW
#define SW_SHOW 5
#endif
#ifndef SW_SHOWDEFAULT
#define SW_SHOWDEFAULT 10
#endif
#ifndef SW_SHOWMAXIMIZED
#define SW_SHOWMAXIMIZED 3
#endif
#ifndef SW_SHOWMINIMIZED
#define SW_SHOWMINIMIZED 2
#endif
#ifndef SW_SHOWMINNOACTIVE
#define SW_SHOWMINNOACTIVE 7
#endif
#ifndef SW_SHOWNA
#define SW_SHOWNA 8
#endif
#ifndef SW_SHOWNOACTIVATE
#define SW_SHOWNOACTIVATE 4
#endif
#ifndef SW_SHOWNORMAL
#define SW_SHOWNORMAL 1
#endif
#ifndef TME_CANCEL
#define TME_CANCEL 0x80000000
#endif
#ifndef TME_HOVER
#define TME_HOVER 0x00000001
#endif
#ifndef TME_LEAVE
#define TME_LEAVE 0x00000002
#endif
#ifndef TME_NONCLIENT
#define TME_NONCLIENT 0x00000010
#endif
#ifndef TME_QUERY
#define TME_QUERY 0x40000000
#endif
#ifndef VK_ADD
#define VK_ADD 0x6B
#endif
#ifndef VK_BACK
#define VK_BACK 0x08
#endif
#ifndef VK_CANCEL
#define VK_CANCEL 0x03
#endif
#ifndef VK_CAPITAL
#define VK_CAPITAL 0x14
#endif
#ifndef VK_CONTROL
#define VK_CONTROL 0x11
#endif
#ifndef VK_DELETE
#define VK_DELETE 0x2E
#endif
#ifndef VK_DIVIDE
#define VK_DIVIDE 0x6F
#endif
#ifndef VK_DOWN
#define VK_DOWN 0x28
#endif
#ifndef VK_END
#define VK_END 0x23
#endif
#ifndef VK_ESCAPE
#define VK_ESCAPE 0x1B
#endif
#ifndef VK_EXECUTE
#define VK_EXECUTE 0x2B
#endif
#ifndef VK_F10
#define VK_F10 0x79
#endif
#ifndef VK_HOME
#define VK_HOME 0x24
#endif
#ifndef VK_INSERT
#define VK_INSERT 0x2D
#endif
#ifndef VK_LBUTTON
#define VK_LBUTTON 0x01
#endif
#ifndef VK_LCONTROL
#define VK_LCONTROL 0xA2
#endif
#ifndef VK_LEFT
#define VK_LEFT 0x25
#endif
#ifndef VK_LMENU
#define VK_LMENU 0xA4
#endif
#ifndef VK_LSHIFT
#define VK_LSHIFT 0xA0
#endif
#ifndef VK_MBUTTON
#define VK_MBUTTON 0x04
#endif
#ifndef VK_MENU
#define VK_MENU 0x12
#endif
#ifndef VK_MULTIPLY
#define VK_MULTIPLY 0x6A
#endif
#ifndef VK_NEXT
#define VK_NEXT 0x22
#endif
#ifndef VK_NUMLOCK
#define VK_NUMLOCK 0x90
#endif
#ifndef VK_OEM_1
#define VK_OEM_1 0xBA
#endif
#ifndef VK_OEM_3
#define VK_OEM_3 0xC0
#endif
#ifndef VK_OEM_4
#define VK_OEM_4 0xDB
#endif
#ifndef VK_PAUSE
#define VK_PAUSE 0x13
#endif
#ifndef VK_PRIOR
#define VK_PRIOR 0x21
#endif
#ifndef VK_RBUTTON
#define VK_RBUTTON 0x02
#endif
#ifndef VK_RCONTROL
#define VK_RCONTROL 0xA3
#endif
#ifndef VK_RETURN
#define VK_RETURN 0x0D
#endif
#ifndef VK_RIGHT
#define VK_RIGHT 0x27
#endif
#ifndef VK_RMENU
#define VK_RMENU 0xA5
#endif
#ifndef VK_RSHIFT
#define VK_RSHIFT 0xA1
#endif
#ifndef VK_SHIFT
#define VK_SHIFT 0x10
#endif
#ifndef VK_SNAPSHOT
#define VK_SNAPSHOT 0x2C
#endif
#ifndef VK_SPACE
#define VK_SPACE 0x20
#endif
#ifndef VK_SUBTRACT
#define VK_SUBTRACT 0x6D
#endif
#ifndef VK_TAB
#define VK_TAB 0x09
#endif
#ifndef VK_UP
#define VK_UP 0x26
#endif
#ifndef VK_XBUTTON1
#define VK_XBUTTON1 0x05
#endif
#ifndef VK_XBUTTON2
#define VK_XBUTTON2 0x06
#endif
#ifndef WM_ACTIVATE
#define WM_ACTIVATE 0x0006
#endif
#ifndef WM_ACTIVATEAPP
#define WM_ACTIVATEAPP 0x001c
#endif
#ifndef WM_APPCOMMAND
#define WM_APPCOMMAND 0x0319
#endif
#ifndef WM_CANCELMODE
#define WM_CANCELMODE 0x001f
#endif
#ifndef WM_CAPTURECHANGED
#define WM_CAPTURECHANGED 0x0215
#endif
#ifndef WM_CHANGECBCHAIN
#define WM_CHANGECBCHAIN 0x030D
#endif
#ifndef WM_CHAR
#define WM_CHAR 0x0102
#endif
#ifndef WM_CHARTOITEM
#define WM_CHARTOITEM 0x002f
#endif
#ifndef WM_CHILDACTIVATE
#define WM_CHILDACTIVATE 0x0022
#endif
#ifndef WM_CLOSE
#define WM_CLOSE 0x0010
#endif
#ifndef WM_COMMAND
#define WM_COMMAND 0x0111
#endif
#ifndef WM_COMPAREITEM
#define WM_COMPAREITEM 0x0039
#endif
#ifndef WM_CONTEXTMENU
#define WM_CONTEXTMENU 0x007b
#endif
#ifndef WM_COPYDATA
#define WM_COPYDATA 0x004a
#endif
#ifndef WM_CREATE
#define WM_CREATE 0x0001
#endif
#ifndef WM_CTLCOLOR
#define WM_CTLCOLOR 0x0019 /* Added from windowsx.h */
#endif
#ifndef WM_CTLCOLORBTN
#define WM_CTLCOLORBTN 0x0135
#endif
#ifndef WM_CTLCOLOREDIT
#define WM_CTLCOLOREDIT 0x0133
#endif
#ifndef WM_CTLCOLORLISTBOX
#define WM_CTLCOLORLISTBOX 0x0134
#endif
#ifndef WM_CTLCOLORSTATIC
#define WM_CTLCOLORSTATIC 0x0138
#endif
#ifndef WM_DEADCHAR
#define WM_DEADCHAR 0x0103
#endif
#ifndef WM_DESTROY
#define WM_DESTROY 0x0002
#endif
#ifndef WM_DESTROYCLIPBOARD
#define WM_DESTROYCLIPBOARD 0x0307
#endif
#ifndef WM_DEVICECHANGE
#define WM_DEVICECHANGE 0x0219
#endif
#ifndef WM_DISPLAYCHANGE
#define WM_DISPLAYCHANGE 0x007e
#endif
#ifndef WM_DRAWCLIPBOARD
#define WM_DRAWCLIPBOARD 0x0308
#endif
#ifndef WM_DRAWITEM
#define WM_DRAWITEM 0x002b
#endif
#ifndef WM_ENABLE
#define WM_ENABLE 0x000a
#endif
#ifndef WM_ENTERIDLE
#define WM_ENTERIDLE 0x0121
#endif
#ifndef WM_ENTERMENULOOP
#define WM_ENTERMENULOOP 0x0211
#endif
#ifndef WM_ERASEBKGND
#define WM_ERASEBKGND 0x0014
#endif
#ifndef WM_EXITMENULOOP
#define WM_EXITMENULOOP 0x0212
#endif
#ifndef WM_GETDLGCODE
#define WM_GETDLGCODE 0x0087
#endif
#ifndef WM_GETFONT
#define WM_GETFONT 0x0031
#endif
#ifndef WM_GETMINMAXINFO
#define WM_GETMINMAXINFO 0x0024
#endif
#ifndef WM_GETTEXT
#define WM_GETTEXT 0x000d
#endif
#ifndef WM_GETTEXTLENGTH
#define WM_GETTEXTLENGTH 0x000e
#endif
#ifndef WM_INITDIALOG
#define WM_INITDIALOG 0x0110
#endif
#ifndef WM_INITMENU
#define WM_INITMENU 0x0116
#endif
#ifndef WM_INITMENUPOPUP
#define WM_INITMENUPOPUP 0x0117
#endif
#ifndef WM_KEYDOWN
#define WM_KEYDOWN WM_KEYFIRST
#endif
#ifndef WM_KEYFIRST
#define WM_KEYFIRST 0x0100
#endif
#ifndef WM_KEYUP
#define WM_KEYUP 0x0101
#endif
#ifndef WM_KILLFOCUS
#define WM_KILLFOCUS 0x0008
#endif
#ifndef WM_LBTRACKPOINT
#define WM_LBTRACKPOINT 0x0131 /* DDK / Win16 */
#endif
#ifndef WM_LBUTTONDBLCLK
#define WM_LBUTTONDBLCLK 0x0203
#endif
#ifndef WM_LBUTTONDOWN
#define WM_LBUTTONDOWN 0x0201
#endif
#ifndef WM_LBUTTONUP
#define WM_LBUTTONUP 0x0202
#endif
#ifndef WM_MBUTTONDBLCLK
#define WM_MBUTTONDBLCLK 0x0209
#endif
#ifndef WM_MBUTTONDOWN
#define WM_MBUTTONDOWN 0x0207
#endif
#ifndef WM_MBUTTONUP
#define WM_MBUTTONUP 0x0208
#endif
#ifndef WM_MDIACTIVATE
#define WM_MDIACTIVATE 0x0222
#endif
#ifndef WM_MDICREATE
#define WM_MDICREATE 0x0220
#endif
#ifndef WM_MDIDESTROY
#define WM_MDIDESTROY 0x0221
#endif
#ifndef WM_MDIGETACTIVE
#define WM_MDIGETACTIVE 0x0229
#endif
#ifndef WM_MDIMAXIMIZE
#define WM_MDIMAXIMIZE 0x0225
#endif
#ifndef WM_MDIREFRESHMENU
#define WM_MDIREFRESHMENU 0x0234
#endif
#ifndef WM_MDIRESTORE
#define WM_MDIRESTORE 0x0223
#endif
#ifndef WM_MEASUREITEM
#define WM_MEASUREITEM 0x002c
#endif
#ifndef WM_MENUCHAR
#define WM_MENUCHAR 0x0120
#endif
#ifndef WM_MENUCOMMAND
#define WM_MENUCOMMAND 0x0126
#endif
#ifndef WM_MENUSELECT
#define WM_MENUSELECT 0x011F
#endif
#ifndef WM_MOUSEACTIVATE
#define WM_MOUSEACTIVATE 0x0021
#endif
#ifndef WM_MOUSEFIRST
#define WM_MOUSEFIRST 0x0200
#endif
#ifndef WM_MOUSEHOVER
#define WM_MOUSEHOVER 0x02A1
#endif
#ifndef WM_MOUSELEAVE
#define WM_MOUSELEAVE 0x02A3
#endif
#ifndef WM_MOUSEMOVE
#define WM_MOUSEMOVE WM_MOUSEFIRST
#endif
#ifndef WM_MOVE
#define WM_MOVE 0x0003
#endif
#ifndef WM_NCACTIVATE
#define WM_NCACTIVATE 0x0086
#endif
#ifndef WM_NCCALCSIZE
#define WM_NCCALCSIZE 0x0083
#endif
#ifndef WM_NCCREATE
#define WM_NCCREATE 0x0081
#endif
#ifndef WM_NCDESTROY
#define WM_NCDESTROY 0x0082
#endif
#ifndef WM_NCHITTEST
#define WM_NCHITTEST 0x0084
#endif
#ifndef WM_NCLBUTTONDOWN
#define WM_NCLBUTTONDOWN 0x00a1
#endif
#ifndef WM_NCPAINT
#define WM_NCPAINT 0x0085
#endif
#ifndef WM_NCXBUTTONUP
#define WM_NCXBUTTONUP 0x00ac
#endif
#ifndef WM_NEXTDLGCTL
#define WM_NEXTDLGCTL 0x0028
#endif
#ifndef WM_NOTIFY
#define WM_NOTIFY 0x004e
#endif
#ifndef WM_PAINT
#define WM_PAINT 0x000f
#endif
#ifndef WM_PALETTECHANGED
#define WM_PALETTECHANGED 0x0311
#endif
#ifndef WM_PARENTNOTIFY
#define WM_PARENTNOTIFY 0x0210
#endif
#ifndef WM_PRINT
#define WM_PRINT 0x0317
#endif
#ifndef WM_PRINTCLIENT
#define WM_PRINTCLIENT 0x0318
#endif
#ifndef WM_QUERYDRAGICON
#define WM_QUERYDRAGICON 0x0037
#endif
#ifndef WM_QUERYOPEN
#define WM_QUERYOPEN 0x0013
#endif
#ifndef WM_QUIT
#define WM_QUIT 0x0012
#endif
#ifndef WM_RBUTTONDBLCLK
#define WM_RBUTTONDBLCLK 0x0206
#endif
#ifndef WM_RBUTTONDOWN
#define WM_RBUTTONDOWN 0x0204
#endif
#ifndef WM_RBUTTONUP
#define WM_RBUTTONUP 0x0205
#endif
#ifndef WM_SETCURSOR
#define WM_SETCURSOR 0x0020
#endif
#ifndef WM_SETFOCUS
#define WM_SETFOCUS 0x0007
#endif
#ifndef WM_SETFONT
#define WM_SETFONT 0x0030
#endif
#ifndef WM_SETICON
#define WM_SETICON 0x0080
#endif
#ifndef WM_SETREDRAW
#define WM_SETREDRAW 0x000b
#endif
#ifndef WM_SETTEXT
#define WM_SETTEXT 0x000c
#endif
#ifndef WM_SHOWWINDOW
#define WM_SHOWWINDOW 0x0018
#endif
#ifndef WM_SIZE
#define WM_SIZE 0x0005
#endif
#ifndef WM_STYLECHANGED
#define WM_STYLECHANGED 0x007d
#endif
#ifndef WM_STYLECHANGING
#define WM_STYLECHANGING 0x007c
#endif
#ifndef WM_SYNCPAINT
#define WM_SYNCPAINT 0x0088
#endif
#ifndef WM_SYSCHAR
#define WM_SYSCHAR 0x0106
#endif
#ifndef WM_SYSCOMMAND
#define WM_SYSCOMMAND 0x0112
#endif
#ifndef WM_SYSKEYDOWN
#define WM_SYSKEYDOWN 0x0104
#endif
#ifndef WM_SYSKEYUP
#define WM_SYSKEYUP 0x0105
#endif
#ifndef WM_TIMER
#define WM_TIMER 0x0113
#endif
#ifndef WM_UNICHAR
#define WM_UNICHAR 0x0109
#endif
#ifndef WM_UNINITMENUPOPUP
#define WM_UNINITMENUPOPUP 0x0125
#endif
#ifndef WM_USER
#define WM_USER 0x0400
#endif
#ifndef WM_VKEYTOITEM
#define WM_VKEYTOITEM 0x002e
#endif
#ifndef WM_WINDOWPOSCHANGED
#define WM_WINDOWPOSCHANGED 0x0047
#endif
#ifndef WM_WINDOWPOSCHANGING
#define WM_WINDOWPOSCHANGING 0x0046
#endif
#ifndef WM_XBUTTONDOWN
#define WM_XBUTTONDOWN 0x020B
#endif
#ifndef WM_XBUTTONUP
#define WM_XBUTTONUP 0x020C
#endif
#ifndef WS_ACTIVECAPTION
#define WS_ACTIVECAPTION 0x0001
#endif
#ifndef WS_BORDER
#define WS_BORDER __MSABI_LONG(0x00800000)
#endif
#ifndef WS_CAPTION
#define WS_CAPTION (WS_BORDER | WS_DLGFRAME)
#endif
#ifndef WS_CHILD
#define WS_CHILD __MSABI_LONG(0x40000000)
#endif
#ifndef WS_CLIPCHILDREN
#define WS_CLIPCHILDREN __MSABI_LONG(0x02000000)
#endif
#ifndef WS_CLIPSIBLINGS
#define WS_CLIPSIBLINGS __MSABI_LONG(0x04000000)
#endif
#ifndef WS_DISABLED
#define WS_DISABLED __MSABI_LONG(0x08000000)
#endif
#ifndef WS_DLGFRAME
#define WS_DLGFRAME __MSABI_LONG(0x00400000)
#endif
#ifndef WS_EX_CLIENTEDGE
#define WS_EX_CLIENTEDGE __MSABI_LONG(0x00000200)
#endif
#ifndef WS_EX_COMPOSITED
#define WS_EX_COMPOSITED __MSABI_LONG(0x02000000)
#endif
#ifndef WS_EX_CONTROLPARENT
#define WS_EX_CONTROLPARENT __MSABI_LONG(0x00010000)
#endif
#ifndef WS_EX_DLGMODALFRAME
#define WS_EX_DLGMODALFRAME __MSABI_LONG(0x00000001)
#endif
#ifndef WS_EX_LAYERED
#define WS_EX_LAYERED __MSABI_LONG(0x00080000)
#endif
#ifndef WS_EX_LAYOUTRTL
#define WS_EX_LAYOUTRTL __MSABI_LONG(0x00400000)
#endif
#ifndef WS_EX_MDICHILD
#define WS_EX_MDICHILD __MSABI_LONG(0x00000040)
#endif
#ifndef WS_EX_NOACTIVATE
#define WS_EX_NOACTIVATE __MSABI_LONG(0x08000000)
#endif
#ifndef WS_EX_NOPARENTNOTIFY
#define WS_EX_NOPARENTNOTIFY __MSABI_LONG(0x00000004)
#endif
#ifndef WS_EX_STATICEDGE
#define WS_EX_STATICEDGE __MSABI_LONG(0x00020000)
#endif
#ifndef WS_EX_TOOLWINDOW
#define WS_EX_TOOLWINDOW __MSABI_LONG(0x00000080)
#endif
#ifndef WS_EX_TOPMOST
#define WS_EX_TOPMOST __MSABI_LONG(0x00000008)
#endif
#ifndef WS_EX_TRANSPARENT
#define WS_EX_TRANSPARENT __MSABI_LONG(0x00000020)
#endif
#ifndef WS_EX_WINDOWEDGE
#define WS_EX_WINDOWEDGE __MSABI_LONG(0x00000100)
#endif
#ifndef WS_GROUP
#define WS_GROUP __MSABI_LONG(0x00020000)
#endif
#ifndef WS_HSCROLL
#define WS_HSCROLL __MSABI_LONG(0x00100000)
#endif
#ifndef WS_MAXIMIZE
#define WS_MAXIMIZE __MSABI_LONG(0x01000000)
#endif
#ifndef WS_MAXIMIZEBOX
#define WS_MAXIMIZEBOX __MSABI_LONG(0x00010000)
#endif
#ifndef WS_MINIMIZE
#define WS_MINIMIZE __MSABI_LONG(0x20000000)
#endif
#ifndef WS_POPUP
#define WS_POPUP __MSABI_LONG(0x80000000)
#endif
#ifndef WS_SYSMENU
#define WS_SYSMENU __MSABI_LONG(0x00080000)
#endif
#ifndef WS_TABSTOP
#define WS_TABSTOP __MSABI_LONG(0x00010000)
#endif
#ifndef WS_THICKFRAME
#define WS_THICKFRAME __MSABI_LONG(0x00040000)
#endif
#ifndef WS_VISIBLE
#define WS_VISIBLE __MSABI_LONG(0x10000000)
#endif
#ifndef WS_VSCROLL
#define WS_VSCROLL __MSABI_LONG(0x00200000)
#endif
namespace User32 {
inline int FlToAscii(UINT virtualKey, const uint8_t* keyState, uint16_t* chars) {
    if (!chars) return 0;
    auto down = [&](UINT vk) { return keyState && (keyState[vk] & 0x80); };
    const bool shift = down(0x10) || down(0xA0) || down(0xA1);
    const bool ctrl = down(0x11) || down(0xA2) || down(0xA3);
    const bool alt = down(0x12) || down(0xA4) || down(0xA5);
    const bool caps = keyState && (keyState[0x14] & 0x01);
    auto put = [&](int ch) { chars[0] = static_cast<uint16_t>(ch); return 1; };
    if (ctrl) {
        if (alt) return 0; // The US layout has no AltGr characters.
        if (virtualKey >= 'A' && virtualKey <= 'Z') return put(virtualKey - 'A' + 1);
        switch (virtualKey) {
        case 0x08: return put(0x7F); // Ctrl+Backspace
        case 0x0D: return shift ? 0 : put('\n');
        case 0x1B: return put(0x1B);
        case 0x20: return put(' ');
        case '2': return shift ? put(0) : 0;
        case '6': return shift ? put(0x1E) : 0;
        case 0xBD: return shift ? put(0x1F) : 0;
        case 0xDB: return put(0x1B);
        case 0xDC: return put(0x1C);
        case 0xDD: return put(0x1D);
        default: return 0;
        }
    }
    switch (virtualKey) {
    case 0x08: return put('\b'); // VK_BACK
    case 0x09: return put('\t'); // VK_TAB
    case 0x0D: return put('\r'); // VK_RETURN
    case 0x1B: return put(0x1B); // VK_ESCAPE
    case 0x20: return put(' ');  // VK_SPACE
    default: break;
    }
    if (virtualKey >= 'A' && virtualKey <= 'Z') {
        return put(shift != caps ? static_cast<int>(virtualKey) : static_cast<int>(virtualKey + ('a' - 'A')));
    }
    if (virtualKey >= '0' && virtualKey <= '9')
        return put(shift ? ")!@#$%^&*("[virtualKey - '0'] : static_cast<int>(virtualKey));
    if (virtualKey >= 0x60 && virtualKey <= 0x69) return put('0' + static_cast<int>(virtualKey - 0x60)); // VK_NUMPAD0-9
    switch (virtualKey) {
    case 0x6A: return put('*');                // VK_MULTIPLY
    case 0x6B: return put('+');                // VK_ADD
    case 0x6D: return put('-');                // VK_SUBTRACT
    case 0x6E: return put('.');                // VK_DECIMAL
    case 0x6F: return put('/');                // VK_DIVIDE
    case 0xBA: return put(shift ? ':' : ';');  // VK_OEM_1
    case 0xBB: return put(shift ? '+' : '=');  // VK_OEM_PLUS
    case 0xBC: return put(shift ? '<' : ',');  // VK_OEM_COMMA
    case 0xBD: return put(shift ? '_' : '-');  // VK_OEM_MINUS
    case 0xBE: return put(shift ? '>' : '.');  // VK_OEM_PERIOD
    case 0xBF: return put(shift ? '?' : '/');  // VK_OEM_2
    case 0xC0: return put(shift ? '~' : '`');  // VK_OEM_3
    case 0xDB: return put(shift ? '{' : '[');  // VK_OEM_4
    case 0xDC: return put(shift ? '|' : '\\'); // VK_OEM_5
    case 0xDD: return put(shift ? '}' : ']');  // VK_OEM_6
    case 0xDE: return put(shift ? '"' : '\''); // VK_OEM_7
    default: return 0;
    }
}
}
