*> ============================================================================
*> COBOL-V Self-Hosted Compiler (cobolv_self.cob)
*> Compiles COBOL-V Core source code into valid Vulkan SPIR-V 1.3 binary
*> directly on the GPU as a Vulkan 1.2 compute shader (zero descriptor sets).
*> ============================================================================
IDENTIFICATION DIVISION.
PROGRAM-ID. COBOLV-SELFHOST.

ENVIRONMENT DIVISION.
CONFIGURATION SECTION.
OBJECT-COMPUTER. VULKAN-COMPUTE-SHADER.
SPECIAL-NAMES.
    LOCAL-SIZE IS (1, 1, 1).

INPUT-OUTPUT SECTION.
FILE-CONTROL.
    SELECT PUSH-SETTINGS ASSIGN TO "GPU-PUSH-CONSTANT"
        ORGANIZATION IS ACCESS-PUSH.

DATA DIVISION.
FILE SECTION.
FD PUSH-SETTINGS.
01 PUSH-DATA.
    05 SRC-PTR     USAGE IS POINTER TO SRC-BUF.
    05 OUT-PTR     USAGE IS POINTER TO OUT-BUF.
    05 SCRATCH-PTR USAGE IS POINTER TO SCRATCH-BUF.
    05 TOK-PTR     USAGE IS POINTER TO TOK-BUF.
    05 SYM-PTR     USAGE IS POINTER TO SYM-BUF.
    05 STATUS-PTR  USAGE IS POINTER TO STATUS-REC.
    05 SRC-LEN     PIC U.
    05 OUT-CAP     PIC U.

LINKAGE SECTION.
01 SRC-BUF BASED.
    05 SRC-CH PIC U OCCURS UNBOUNDED TIMES.
01 OUT-BUF BASED.
    05 OUT-W PIC U OCCURS UNBOUNDED TIMES.
01 SCRATCH-BUF BASED.
    05 SCR-W PIC U OCCURS UNBOUNDED TIMES.
01 TOK-BUF BASED.
    05 TOK-W PIC U OCCURS UNBOUNDED TIMES.
01 SYM-BUF BASED.
    05 SYM-W PIC U OCCURS UNBOUNDED TIMES.
01 STATUS-REC BASED.
    05 ST-OUT-WORDS PIC U.
    05 ST-STATUS    PIC U.
    05 ST-ERR-LINE  PIC U.
    05 ST-ERR-TOK   PIC U.
    05 ST-TOK-COUNT PIC U.
    05 ST-SYM-COUNT PIC U.
    05 ST-BOUND-ID  PIC U.
    05 ST-PAD       PIC U.

WORKING-STORAGE SECTION.
*> Compiler status & counters
01 ERR-CODE     PIC U VALUE 0.
01 ERR-LINE     PIC U VALUE 0.
01 ERR-TOK      PIC U VALUE 0.
01 NEXT-ID      PIC U VALUE 1.
01 TOK-COUNT    PIC U VALUE 0.
01 TOK-POS      PIC U VALUE 0.
01 SYM-COUNT    PIC U VALUE 0.
01 CONST-COUNT  PIC U VALUE 0.
01 PTRT-COUNT   PIC U VALUE 0.
01 PARA-COUNT   PIC U VALUE 0.

*> Stream write lengths (in SCRATCH-BUF slices of 65536 words each)
*>   0: capStream   (base 0)
*>   1: annoStream  (base 65536)
*>   2: typeStream  (base 131072)
*>   3: bodyStream  (base 196608)
01 CAP-LEN      PIC U VALUE 0.
01 ANNO-LEN     PIC U VALUE 0.
01 TYPE-LEN     PIC U VALUE 0.
01 BODY-LEN     PIC U VALUE 0.
01 CUR-STRM     PIC U VALUE 0.
01 W-WORD       PIC U VALUE 0.
01 W-OP         PIC U VALUE 0.
01 W-CNT        PIC U VALUE 0.
01 W-A0         PIC U VALUE 0.
01 W-A1         PIC U VALUE 0.
01 W-A2         PIC U VALUE 0.
01 W-A3         PIC U VALUE 0.
01 W-A4         PIC U VALUE 0.
01 W-A5         PIC U VALUE 0.

*> Core SPIR-V type & entry IDs
01 ID-VOID      PIC U VALUE 0.
01 ID-VFUNC     PIC U VALUE 0.
01 ID-BOOL      PIC U VALUE 0.
01 ID-U32       PIC U VALUE 0.
01 ID-I32       PIC U VALUE 0.
01 ID-EXT       PIC U VALUE 0.
01 ID-MAIN      PIC U VALUE 0.
01 ID-PUSH-BLK  PIC U VALUE 0.
01 ID-PUSH-VAR  PIC U VALUE 0.
01 USES-BDA     PIC U VALUE 0.
01 LOC-X        PIC U VALUE 1.
01 LOC-Y        PIC U VALUE 1.
01 LOC-Z        PIC U VALUE 1.
01 BLK-TERM     PIC U VALUE 0.

*> Lexer temporaries
01 LX-POS       PIC U VALUE 0.
01 LX-LINE      PIC U VALUE 1.
01 LX-CH        PIC U VALUE 0.
01 LX-NXT       PIC U VALUE 0.
01 LX-HASH      PIC U VALUE 0.
01 LX-VAL       PIC U VALUE 0.
01 LX-KIND      PIC U VALUE 0.
01 LX-LOOP      PIC U VALUE 0.

*> Current token peek cache
01 TK-KIND      PIC U VALUE 0.
01 TK-HASH      PIC U VALUE 0.
01 TK-VAL       PIC U VALUE 0.
01 TK-LINE      PIC U VALUE 0.
01 NX-KIND      PIC U VALUE 0.
01 NX-HASH      PIC U VALUE 0.

*> Dedicated helper temporaries (never clobber callers!)
01 EW-K         PIC U VALUE 0.
01 PK-J         PIC U VALUE 0.
01 PK-K         PIC U VALUE 0.
01 GC-I         PIC U VALUE 0.
01 GC-J         PIC U VALUE 0.
01 GC-K         PIC U VALUE 0.
01 GC-STRM      PIC U VALUE 0.
01 GP-I         PIC U VALUE 0.
01 GP-J         PIC U VALUE 0.
01 GP-K         PIC U VALUE 0.
01 GP-STRM      PIC U VALUE 0.
01 FS-I         PIC U VALUE 0.
01 FS-J         PIC U VALUE 0.
01 FS-K         PIC U VALUE 0.
01 FS-A         PIC U VALUE 0.
01 FS-B         PIC U VALUE 0.
01 LD-TY        PIC U VALUE 0.
01 LD-PTR       PIC U VALUE 0.
01 LD-SC        PIC U VALUE 0.
01 LD-ALN       PIC U VALUE 4.
01 LD-RES       PIC U VALUE 0.
01 ST-PTR       PIC U VALUE 0.
01 ST-VAL       PIC U VALUE 0.
01 ST-SC        PIC U VALUE 0.
01 ST-ALN       PIC U VALUE 4.
01 PR-OPEN      PIC U VALUE 0.
01 PR-A         PIC U VALUE 0.
01 PR-B         PIC U VALUE 0.
01 PR-C         PIC U VALUE 0.
01 PR-D         PIC U VALUE 0.
01 PR-F         PIC U VALUE 0.
01 PR-G         PIC U VALUE 0.
01 PR-H         PIC U VALUE 0.
01 PR-I         PIC U VALUE 0.
01 PR-TY        PIC U VALUE 0.
01 PR-J         PIC U VALUE 0.
01 PR-K         PIC U VALUE 0.
01 LV-IDX       PIC U VALUE 0.

*> Symbol lookup & emission temporaries
01 FIND-HASH    PIC U VALUE 0.
01 FIND-PARENT  PIC U VALUE 0.
01 FIND-KIND    PIC U VALUE 0.
01 FIND-RES     PIC U VALUE 0.
01 FIND-IDX     PIC U VALUE 0.
01 TMP-A        PIC U VALUE 0.
01 TMP-B        PIC U VALUE 0.
01 TMP-C        PIC U VALUE 0.
01 TMP-D        PIC U VALUE 0.
01 TMP-E        PIC U VALUE 0.
01 TMP-F        PIC U VALUE 0.
01 TMP-G        PIC U VALUE 0.
01 TMP-H        PIC U VALUE 0.
01 TMP-I        PIC U VALUE 0.
01 TMP-J        PIC U VALUE 0.
01 TMP-K        PIC U VALUE 0.

*> Constant & pointer-type helper args/results
01 C-TYPE       PIC U VALUE 0.
01 C-VAL        PIC U VALUE 0.
01 C-RES        PIC U VALUE 0.
01 PT-BASE      PIC U VALUE 0.
01 PT-SC        PIC U VALUE 0.
01 PT-RES       PIC U VALUE 0.

*> Struct emission temporaries (up to 64 members per struct)
01 MB-CNT       PIC U VALUE 0.
01 MB-TID       PIC U OCCURS 64 TIMES.
01 MB-SYM       PIC U OCCURS 64 TIMES.
01 MB-OFF       PIC U OCCURS 64 TIMES.
01 MB-ALN       PIC U OCCURS 64 TIMES.
01 CUR-REC-SYM  PIC U VALUE 0.
01 CUR-SEC      PIC U VALUE 0.

*> Expression Shunting-Yard stacks
01 OP-SP        PIC U VALUE 0.
01 OP-STK       PIC U OCCURS 64 TIMES.
01 OP-AUX       PIC U OCCURS 64 TIMES.
01 OP-AUX2      PIC U OCCURS 64 TIMES.
01 VAL-SP       PIC U VALUE 0.
01 VAL-ID       PIC U OCCURS 64 TIMES.
01 VAL-TY       PIC U OCCURS 64 TIMES.
01 EX-EXPECT    PIC U VALUE 0.
01 EX-RES-ID    PIC U VALUE 0.
01 EX-RES-TY    PIC U VALUE 0.
01 EX-WANT-OP   PIC U VALUE 0.
01 EX-DONE      PIC U VALUE 0.
01 EX-OP        PIC U VALUE 0.
01 RED-OP       PIC U VALUE 0.
01 EX-PREC      PIC U VALUE 0.
01 EX-TPREC     PIC U VALUE 0.
01 EX-L-ID      PIC U VALUE 0.
01 EX-L-TY      PIC U VALUE 0.
01 EX-R-ID      PIC U VALUE 0.
01 EX-R-TY      PIC U VALUE 0.
01 EX-OUT-ID    PIC U VALUE 0.
01 EX-OUT-TY    PIC U VALUE 0.
01 EX-SYM       PIC U VALUE 0.
01 EX-PSYM      PIC U VALUE 0.
01 EX-IS-ARR    PIC U VALUE 0.

*> Lvalue parsing outputs
01 LV-PTR-ID    PIC U VALUE 0.
01 LV-VAL-TY    PIC U VALUE 0.
01 LV-SC        PIC U VALUE 0.
01 LV-ALN       PIC U VALUE 4.
01 LV-SYM       PIC U VALUE 0.

*> Control-flow stack (depth 32)
01 CF-SP        PIC U VALUE 0.
01 CF-KIND      PIC U OCCURS 32 TIMES.
01 CF-L1        PIC U OCCURS 32 TIMES.
01 CF-L2        PIC U OCCURS 32 TIMES.
01 CF-L3        PIC U OCCURS 32 TIMES.
01 CF-FLAG      PIC U OCCURS 32 TIMES.
01 CF-BASE      PIC U OCCURS 32 TIMES.
01 CF-CUR       PIC U OCCURS 32 TIMES.

*> Switch case label pool (across nested EVALUATE blocks)
01 SW-TOP       PIC U VALUE 0.
01 SW-LBLS      PIC U OCCURS 256 TIMES.
01 SW-VALS      PIC U OCCURS 256 TIMES.
01 SW-VGRP      PIC U OCCURS 256 TIMES.
01 SW-VCNT      PIC U VALUE 0.
01 SW-GCNT      PIC U VALUE 0.
01 SW-HAS-OTH   PIC U VALUE 0.

*> Paragraph tracking
01 CUR-PARA-IDX PIC U VALUE 0.
01 IN-MAIN-PARA PIC U VALUE 0.

PROCEDURE DIVISION.

MAIN-LOGIC.
    SET ADDRESS OF SRC-BUF TO SRC-PTR OF PUSH-DATA.
    SET ADDRESS OF OUT-BUF TO OUT-PTR OF PUSH-DATA.
    SET ADDRESS OF SCRATCH-BUF TO SCRATCH-PTR OF PUSH-DATA.
    SET ADDRESS OF TOK-BUF TO TOK-PTR OF PUSH-DATA.
    SET ADDRESS OF SYM-BUF TO SYM-PTR OF PUSH-DATA.
    SET ADDRESS OF STATUS-REC TO STATUS-PTR OF PUSH-DATA.

    PERFORM LEX-SOURCE.
    IF ERR-CODE = 0
        PERFORM PARSE-AND-EMIT-DECLS
    END-IF.
    IF ERR-CODE = 0
        PERFORM PRESCAN-PARAS
    END-IF.
    IF ERR-CODE = 0
        PERFORM EMIT-HEADER-STREAMS
    END-IF.
    IF ERR-CODE = 0
        PERFORM EMIT-PROCEDURE
    END-IF.
    IF ERR-CODE = 0
        PERFORM STITCH-OUTPUT
    END-IF.

    MOVE ERR-CODE TO ST-STATUS OF STATUS-REC.
    MOVE ERR-LINE TO ST-ERR-LINE OF STATUS-REC.
    MOVE ERR-TOK TO ST-ERR-TOK OF STATUS-REC.
    MOVE TOK-COUNT TO ST-TOK-COUNT OF STATUS-REC.
    MOVE SYM-COUNT TO ST-SYM-COUNT OF STATUS-REC.
    MOVE NEXT-ID TO ST-BOUND-ID OF STATUS-REC.
    GOBACK.

*> ============================================================================
*> STREAM & SPIR-V INSTRUCTION HELPERS
*> ============================================================================
EMIT-WORD.
    EVALUATE CUR-STRM
        WHEN 0
            MOVE W-WORD TO SCR-W(CAP-LEN) OF SCRATCH-BUF
            COMPUTE CAP-LEN = CAP-LEN + 1
        WHEN 1
            COMPUTE EW-K = 65536 + ANNO-LEN
            MOVE W-WORD TO SCR-W(EW-K) OF SCRATCH-BUF
            COMPUTE ANNO-LEN = ANNO-LEN + 1
        WHEN 2
            COMPUTE EW-K = 131072 + TYPE-LEN
            MOVE W-WORD TO SCR-W(EW-K) OF SCRATCH-BUF
            COMPUTE TYPE-LEN = TYPE-LEN + 1
        WHEN 3
            COMPUTE EW-K = 196608 + BODY-LEN
            MOVE W-WORD TO SCR-W(EW-K) OF SCRATCH-BUF
            COMPUTE BODY-LEN = BODY-LEN + 1
    END-EVALUATE.

EMIT-OP0.
    COMPUTE W-WORD = (1 BIT-LSHIFT 16) BIT-OR W-OP.
    PERFORM EMIT-WORD.

EMIT-OP1.
    COMPUTE W-WORD = (2 BIT-LSHIFT 16) BIT-OR W-OP.
    PERFORM EMIT-WORD.
    MOVE W-A0 TO W-WORD.
    PERFORM EMIT-WORD.

EMIT-OP2.
    COMPUTE W-WORD = (3 BIT-LSHIFT 16) BIT-OR W-OP.
    PERFORM EMIT-WORD.
    MOVE W-A0 TO W-WORD.
    PERFORM EMIT-WORD.
    MOVE W-A1 TO W-WORD.
    PERFORM EMIT-WORD.

EMIT-OP3.
    COMPUTE W-WORD = (4 BIT-LSHIFT 16) BIT-OR W-OP.
    PERFORM EMIT-WORD.
    MOVE W-A0 TO W-WORD.
    PERFORM EMIT-WORD.
    MOVE W-A1 TO W-WORD.
    PERFORM EMIT-WORD.
    MOVE W-A2 TO W-WORD.
    PERFORM EMIT-WORD.

EMIT-OP4.
    COMPUTE W-WORD = (5 BIT-LSHIFT 16) BIT-OR W-OP.
    PERFORM EMIT-WORD.
    MOVE W-A0 TO W-WORD.
    PERFORM EMIT-WORD.
    MOVE W-A1 TO W-WORD.
    PERFORM EMIT-WORD.
    MOVE W-A2 TO W-WORD.
    PERFORM EMIT-WORD.
    MOVE W-A3 TO W-WORD.
    PERFORM EMIT-WORD.

EMIT-OP5.
    COMPUTE W-WORD = (6 BIT-LSHIFT 16) BIT-OR W-OP.
    PERFORM EMIT-WORD.
    MOVE W-A0 TO W-WORD.
    PERFORM EMIT-WORD.
    MOVE W-A1 TO W-WORD.
    PERFORM EMIT-WORD.
    MOVE W-A2 TO W-WORD.
    PERFORM EMIT-WORD.
    MOVE W-A3 TO W-WORD.
    PERFORM EMIT-WORD.
    MOVE W-A4 TO W-WORD.
    PERFORM EMIT-WORD.

EMIT-OP6.
    COMPUTE W-WORD = (7 BIT-LSHIFT 16) BIT-OR W-OP.
    PERFORM EMIT-WORD.
    MOVE W-A0 TO W-WORD.
    PERFORM EMIT-WORD.
    MOVE W-A1 TO W-WORD.
    PERFORM EMIT-WORD.
    MOVE W-A2 TO W-WORD.
    PERFORM EMIT-WORD.
    MOVE W-A3 TO W-WORD.
    PERFORM EMIT-WORD.
    MOVE W-A4 TO W-WORD.
    PERFORM EMIT-WORD.
    MOVE W-A5 TO W-WORD.
    PERFORM EMIT-WORD.

*> Get or create OpConstant (C-TYPE, C-VAL) -> C-RES
*> Stored in SYM-BUF slice [32768 + i*4 .. +2]
GET-CONST.
    MOVE 0 TO C-RES.
    MOVE 0 TO GC-I.
    PERFORM UNTIL GC-I >= CONST-COUNT OR C-RES <> 0
        COMPUTE GC-J = 32768 + GC-I * 4
        IF SYM-W(GC-J) OF SYM-BUF = C-TYPE
            COMPUTE GC-K = GC-J + 1
            IF SYM-W(GC-K) OF SYM-BUF = C-VAL
                COMPUTE GC-K = GC-J + 2
                MOVE SYM-W(GC-K) OF SYM-BUF TO C-RES
            END-IF
        END-IF
        COMPUTE GC-I = GC-I + 1
    END-PERFORM.
    IF C-RES = 0
        MOVE NEXT-ID TO C-RES
        COMPUTE NEXT-ID = NEXT-ID + 1
        COMPUTE GC-J = 32768 + CONST-COUNT * 4
        MOVE C-TYPE TO SYM-W(GC-J) OF SYM-BUF
        COMPUTE GC-K = GC-J + 1
        MOVE C-VAL TO SYM-W(GC-K) OF SYM-BUF
        COMPUTE GC-K = GC-J + 2
        MOVE C-RES TO SYM-W(GC-K) OF SYM-BUF
        COMPUTE CONST-COUNT = CONST-COUNT + 1
        MOVE CUR-STRM TO GC-STRM
        MOVE 2 TO CUR-STRM
        MOVE 43 TO W-OP
        MOVE C-TYPE TO W-A0
        MOVE C-RES TO W-A1
        MOVE C-VAL TO W-A2
        PERFORM EMIT-OP3
        MOVE GC-STRM TO CUR-STRM
    END-IF.

*> Get or create OpTypePointer (PT-BASE, PT-SC) -> PT-RES
*> Stored in SYM-BUF slice [49152 + i*4 .. +2]
GET-PTR-TYPE.
    MOVE 0 TO PT-RES.
    MOVE 0 TO GP-I.
    PERFORM UNTIL GP-I >= PTRT-COUNT OR PT-RES <> 0
        COMPUTE GP-J = 49152 + GP-I * 4
        IF SYM-W(GP-J) OF SYM-BUF = PT-BASE
            COMPUTE GP-K = GP-J + 1
            IF SYM-W(GP-K) OF SYM-BUF = PT-SC
                COMPUTE GP-K = GP-J + 2
                MOVE SYM-W(GP-K) OF SYM-BUF TO PT-RES
            END-IF
        END-IF
        COMPUTE GP-I = GP-I + 1
    END-PERFORM.
    IF PT-RES = 0
        MOVE NEXT-ID TO PT-RES
        COMPUTE NEXT-ID = NEXT-ID + 1
        COMPUTE GP-J = 49152 + PTRT-COUNT * 4
        MOVE PT-BASE TO SYM-W(GP-J) OF SYM-BUF
        COMPUTE GP-K = GP-J + 1
        MOVE PT-SC TO SYM-W(GP-K) OF SYM-BUF
        COMPUTE GP-K = GP-J + 2
        MOVE PT-RES TO SYM-W(GP-K) OF SYM-BUF
        COMPUTE PTRT-COUNT = PTRT-COUNT + 1
        MOVE CUR-STRM TO GP-STRM
        MOVE 2 TO CUR-STRM
        MOVE 32 TO W-OP
        MOVE PT-RES TO W-A0
        MOVE PT-SC TO W-A1
        MOVE PT-BASE TO W-A2
        PERFORM EMIT-OP3
        MOVE GP-STRM TO CUR-STRM
    END-IF.

*> ============================================================================
*> PASS 1: LEXER
*> ============================================================================
PUSH-TOK.
    COMPUTE TMP-J = TOK-COUNT * 4.
    MOVE LX-KIND TO TOK-W(TMP-J) OF TOK-BUF.
    COMPUTE TMP-K = TMP-J + 1.
    MOVE LX-HASH TO TOK-W(TMP-K) OF TOK-BUF.
    COMPUTE TMP-K = TMP-J + 2.
    MOVE LX-VAL TO TOK-W(TMP-K) OF TOK-BUF.
    COMPUTE TMP-K = TMP-J + 3.
    MOVE LX-LINE TO TOK-W(TMP-K) OF TOK-BUF.
    COMPUTE TOK-COUNT = TOK-COUNT + 1.

LOOKUP-KEYWORD.
    MOVE 1 TO LX-KIND.
    EVALUATE LX-HASH
        WHEN 1761769051 MOVE 100 TO LX-KIND
        WHEN 693207450  MOVE 101 TO LX-KIND
        WHEN 1141373669 MOVE 102 TO LX-KIND
        WHEN 119963950  MOVE 103 TO LX-KIND
        WHEN 1422547942 MOVE 104 TO LX-KIND
        WHEN 673380697  MOVE 105 TO LX-KIND
        WHEN 585527267  MOVE 106 TO LX-KIND
        WHEN 1085095631 MOVE 107 TO LX-KIND
        WHEN 675134083  MOVE 108 TO LX-KIND
        WHEN 1455801720 MOVE 109 TO LX-KIND
        WHEN 152866036  MOVE 110 TO LX-KIND
        WHEN 2141754732 MOVE 111 TO LX-KIND
        WHEN 336047935  MOVE 112 TO LX-KIND
        WHEN 2021679944 MOVE 113 TO LX-KIND
        WHEN 1876668160 MOVE 114 TO LX-KIND
        WHEN 1543464949 MOVE 115 TO LX-KIND
        WHEN 1328019254 MOVE 116 TO LX-KIND
        WHEN 1843990421 MOVE 117 TO LX-KIND
        WHEN 875117229  MOVE 118 TO LX-KIND
        WHEN 1143266252 MOVE 119 TO LX-KIND
        WHEN 569730020  MOVE 120 TO LX-KIND
        WHEN 1016241130 MOVE 121 TO LX-KIND
        WHEN 80807858   MOVE 122 TO LX-KIND
        WHEN 148075463  MOVE 123 TO LX-KIND
        WHEN 466545940  MOVE 124 TO LX-KIND
        WHEN 1761085795 MOVE 125 TO LX-KIND
        WHEN 1342966192 MOVE 126 TO LX-KIND
        WHEN 1275855716 MOVE 127 TO LX-KIND
        WHEN 1191967621 MOVE 128 TO LX-KIND
        WHEN 908008072  MOVE 129 TO LX-KIND
        WHEN 1067902538 MOVE 130 TO LX-KIND
        WHEN 1467815016 MOVE 131 TO LX-KIND
        WHEN 29235659   MOVE 132 TO LX-KIND
        WHEN 698735701  MOVE 133 TO LX-KIND
        WHEN 622060074  MOVE 134 TO LX-KIND
        WHEN 1107706196 MOVE 135 TO LX-KIND
        WHEN 306982938  MOVE 136 TO LX-KIND
        WHEN 1224835811 MOVE 137 TO LX-KIND
        WHEN 1122648243 MOVE 138 TO LX-KIND
        WHEN 149208296  MOVE 139 TO LX-KIND
        WHEN 1491660422 MOVE 140 TO LX-KIND
        WHEN 1777562416 MOVE 141 TO LX-KIND
        WHEN 544828710  MOVE 142 TO LX-KIND
        WHEN 832431690  MOVE 143 TO LX-KIND
        WHEN 83408409   MOVE 144 TO LX-KIND
        WHEN 1894199125 MOVE 145 TO LX-KIND
        WHEN 1885042794 MOVE 146 TO LX-KIND
        WHEN 367037474  MOVE 147 TO LX-KIND
        WHEN 1694091247 MOVE 148 TO LX-KIND
        WHEN 1394236546 MOVE 149 TO LX-KIND
        WHEN 1618779780 MOVE 150 TO LX-KIND
        WHEN 291925446  MOVE 151 TO LX-KIND
        WHEN 2095360516 MOVE 152 TO LX-KIND
        WHEN 737036202  MOVE 153 TO LX-KIND
        WHEN 1683223459 MOVE 154 TO LX-KIND
        WHEN 1705795088 MOVE 155 TO LX-KIND
        WHEN 773770366  MOVE 156 TO LX-KIND
        WHEN 2113977244 MOVE 157 TO LX-KIND
        WHEN 762553512  MOVE 158 TO LX-KIND
        WHEN 1107095515 MOVE 159 TO LX-KIND
        WHEN 594944997  MOVE 160 TO LX-KIND
        WHEN 1651092511 MOVE 161 TO LX-KIND
        WHEN 1365189073 MOVE 162 TO LX-KIND
    END-EVALUATE.

LEX-SOURCE.
    MOVE 0 TO LX-POS.
    MOVE 1 TO LX-LINE.
    MOVE 0 TO TOK-COUNT.

    PERFORM UNTIL LX-POS >= SRC-LEN OF PUSH-DATA OR ERR-CODE <> 0
        MOVE SRC-CH(LX-POS) OF SRC-BUF TO LX-CH

        *> Whitespace: space(32), tab(9), CR(13), LF(10)
        IF LX-CH = 32 OR LX-CH = 9 OR LX-CH = 13
            COMPUTE LX-POS = LX-POS + 1
        ELSE
            IF LX-CH = 10
                COMPUTE LX-LINE = LX-LINE + 1
                COMPUTE LX-POS = LX-POS + 1
            ELSE
                *> Comment *> to end of line
                MOVE 0 TO LX-NXT
                IF LX-POS + 1 < SRC-LEN OF PUSH-DATA
                    COMPUTE TMP-I = LX-POS + 1
                    MOVE SRC-CH(TMP-I) OF SRC-BUF TO LX-NXT
                END-IF
                IF LX-CH = 42 AND LX-NXT = 62
                    COMPUTE LX-POS = LX-POS + 2
                    PERFORM UNTIL LX-POS >= SRC-LEN OF PUSH-DATA OR SRC-CH(LX-POS) OF SRC-BUF = 10
                        COMPUTE LX-POS = LX-POS + 1
                    END-PERFORM
                ELSE
                    *> String literal "..."
                    IF LX-CH = 34
                        COMPUTE LX-POS = LX-POS + 1
                        MOVE LX-POS TO LX-VAL
                        MOVE 0 TO LX-HASH
                        PERFORM UNTIL LX-POS >= SRC-LEN OF PUSH-DATA OR SRC-CH(LX-POS) OF SRC-BUF = 34
                            COMPUTE LX-POS = LX-POS + 1
                        END-PERFORM
                        IF LX-POS < SRC-LEN OF PUSH-DATA
                            COMPUTE LX-POS = LX-POS + 1
                        END-IF
                        MOVE 3 TO LX-KIND
                        PERFORM PUSH-TOK
                    ELSE
                        *> Identifier or keyword: A-Z(65-90), a-z(97-122)
                        IF (LX-CH >= 65 AND LX-CH <= 90) OR (LX-CH >= 97 AND LX-CH <= 122)
                            MOVE 18652613 TO LX-HASH
                            MOVE 1 TO LX-LOOP
                            PERFORM UNTIL LX-LOOP = 0
                                IF LX-POS >= SRC-LEN OF PUSH-DATA
                                    MOVE 0 TO LX-LOOP
                                ELSE
                                    MOVE SRC-CH(LX-POS) OF SRC-BUF TO LX-CH
                                    IF (LX-CH >= 65 AND LX-CH <= 90) OR (LX-CH >= 97 AND LX-CH <= 122) OR (LX-CH >= 48 AND LX-CH <= 57) OR LX-CH = 45
                                        IF LX-CH >= 97 AND LX-CH <= 122
                                            COMPUTE LX-CH = LX-CH - 32
                                        END-IF
                                        COMPUTE LX-HASH = ((LX-HASH BIT-XOR LX-CH) * 16777619) BIT-AND 2147483647
                                        COMPUTE LX-POS = LX-POS + 1
                                    ELSE
                                        MOVE 0 TO LX-LOOP
                                    END-IF
                                END-IF
                            END-PERFORM
                            MOVE 0 TO LX-VAL
                            PERFORM LOOKUP-KEYWORD
                            PERFORM PUSH-TOK
                        ELSE
                            *> Integer literal: 0-9(48-57)
                            IF LX-CH >= 48 AND LX-CH <= 57
                                MOVE 0 TO LX-VAL
                                MOVE 0 TO LX-HASH
                                MOVE 1 TO LX-LOOP
                                PERFORM UNTIL LX-LOOP = 0
                                    IF LX-POS >= SRC-LEN OF PUSH-DATA
                                        MOVE 0 TO LX-LOOP
                                    ELSE
                                        MOVE SRC-CH(LX-POS) OF SRC-BUF TO LX-CH
                                        IF LX-CH >= 48 AND LX-CH <= 57
                                            COMPUTE LX-VAL = LX-VAL * 10 + (LX-CH - 48)
                                            COMPUTE LX-POS = LX-POS + 1
                                        ELSE
                                            MOVE 0 TO LX-LOOP
                                        END-IF
                                    END-IF
                                END-PERFORM
                                MOVE 2 TO LX-KIND
                                PERFORM PUSH-TOK
                            ELSE
                                *> Operators & punctuation
                                MOVE 0 TO LX-HASH
                                MOVE 0 TO LX-VAL
                                EVALUATE LX-CH
                                    WHEN 46
                                        MOVE 10 TO LX-KIND
                                        COMPUTE LX-POS = LX-POS + 1
                                    WHEN 40
                                        MOVE 11 TO LX-KIND
                                        COMPUTE LX-POS = LX-POS + 1
                                    WHEN 41
                                        MOVE 12 TO LX-KIND
                                        COMPUTE LX-POS = LX-POS + 1
                                    WHEN 44
                                        MOVE 13 TO LX-KIND
                                        COMPUTE LX-POS = LX-POS + 1
                                    WHEN 61
                                        MOVE 14 TO LX-KIND
                                        COMPUTE LX-POS = LX-POS + 1
                                    WHEN 43
                                        MOVE 20 TO LX-KIND
                                        COMPUTE LX-POS = LX-POS + 1
                                    WHEN 45
                                        MOVE 21 TO LX-KIND
                                        COMPUTE LX-POS = LX-POS + 1
                                    WHEN 42
                                        MOVE 22 TO LX-KIND
                                        COMPUTE LX-POS = LX-POS + 1
                                    WHEN 47
                                        MOVE 23 TO LX-KIND
                                        COMPUTE LX-POS = LX-POS + 1
                                    WHEN 60
                                        IF LX-NXT = 62
                                            MOVE 15 TO LX-KIND
                                            COMPUTE LX-POS = LX-POS + 2
                                        ELSE
                                            IF LX-NXT = 61
                                                MOVE 18 TO LX-KIND
                                                COMPUTE LX-POS = LX-POS + 2
                                            ELSE
                                                MOVE 16 TO LX-KIND
                                                COMPUTE LX-POS = LX-POS + 1
                                            END-IF
                                        END-IF
                                    WHEN 62
                                        IF LX-NXT = 61
                                            MOVE 19 TO LX-KIND
                                            COMPUTE LX-POS = LX-POS + 2
                                        ELSE
                                            MOVE 17 TO LX-KIND
                                            COMPUTE LX-POS = LX-POS + 1
                                        END-IF
                                    WHEN OTHER
                                        MOVE 1 TO ERR-CODE
                                        MOVE LX-LINE TO ERR-LINE
                                        MOVE LX-CH TO ERR-TOK
                                END-EVALUATE
                                IF ERR-CODE = 0
                                    PERFORM PUSH-TOK
                                END-IF
                            END-IF
                        END-IF
                    END-IF
                END-IF
            END-IF
        END-IF
    END-PERFORM.

    *> Append EOF token
    MOVE 0 TO LX-KIND.
    MOVE 0 TO LX-HASH.
    MOVE 0 TO LX-VAL.
    PERFORM PUSH-TOK.

*> ============================================================================
*> TOKEN & SYMBOL TABLE HELPERS
*> ============================================================================
PEEK-TOK.
    COMPUTE PK-J = TOK-POS * 4.
    MOVE TOK-W(PK-J) OF TOK-BUF TO TK-KIND.
    COMPUTE PK-K = PK-J + 1.
    MOVE TOK-W(PK-K) OF TOK-BUF TO TK-HASH.
    COMPUTE PK-K = PK-J + 2.
    MOVE TOK-W(PK-K) OF TOK-BUF TO TK-VAL.
    COMPUTE PK-K = PK-J + 3.
    MOVE TOK-W(PK-K) OF TOK-BUF TO TK-LINE.
    IF TOK-POS + 1 < TOK-COUNT
        COMPUTE PK-J = (TOK-POS + 1) * 4
        MOVE TOK-W(PK-J) OF TOK-BUF TO NX-KIND
        COMPUTE PK-K = PK-J + 1
        MOVE TOK-W(PK-K) OF TOK-BUF TO NX-HASH
    ELSE
        MOVE 0 TO NX-KIND
        MOVE 0 TO NX-HASH
    END-IF.

ADV-TOK.
    IF TOK-POS + 1 < TOK-COUNT
        COMPUTE TOK-POS = TOK-POS + 1
    END-IF.
    PERFORM PEEK-TOK.

*> Lookup symbol by FIND-HASH, FIND-KIND (0 = any), FIND-PARENT (999999 = any) -> FIND-RES (999999 = not found)
FIND-SYM.
    MOVE 999999 TO FIND-RES.
    MOVE 0 TO FS-I.
    PERFORM UNTIL FS-I >= SYM-COUNT OR FIND-RES <> 999999
        COMPUTE FS-J = FS-I * 8
        IF SYM-W(FS-J) OF SYM-BUF = FIND-HASH
            COMPUTE FS-K = FS-J + 1
            MOVE SYM-W(FS-K) OF SYM-BUF TO FS-A
            COMPUTE FS-K = FS-J + 3
            MOVE SYM-W(FS-K) OF SYM-BUF TO FS-B
            IF (FIND-KIND = 0 OR FS-A = FIND-KIND) AND (FIND-PARENT = 999999 OR FS-B = FIND-PARENT)
                MOVE FS-I TO FIND-RES
            END-IF
        END-IF
        COMPUTE FS-I = FS-I + 1
    END-PERFORM.

*> Get scalar/pointer SPIR-V type ID for baseType (TMP-A) and targetHash (TMP-B) -> TMP-C
GET-SCALAR-TYPE.
    EVALUATE TMP-A
        WHEN 1 MOVE ID-U32 TO TMP-C
        WHEN 2 MOVE ID-I32 TO TMP-C
        WHEN 3 MOVE ID-BOOL TO TMP-C
        WHEN 4
            MOVE TMP-B TO FIND-HASH
            MOVE 3 TO FIND-KIND
            MOVE 999999 TO FIND-PARENT
            PERFORM FIND-SYM
            IF FIND-RES = 999999
                MOVE 2 TO ERR-CODE
                MOVE TK-LINE TO ERR-LINE
                MOVE TMP-B TO ERR-TOK
                MOVE ID-U32 TO TMP-C
            ELSE
                COMPUTE TMP-K = FIND-RES * 8 + 5
                MOVE SYM-W(TMP-K) OF SYM-BUF TO TMP-C
            END-IF
        WHEN OTHER
            MOVE ID-U32 TO TMP-C
    END-EVALUATE.

*> ============================================================================
*> PASS 2: DECLARATION PARSER & TYPE/VARIABLE EMITTER
*> ============================================================================
PARSE-AND-EMIT-DECLS.
    *> Allocate core IDs: 1=MAIN, 2=GLSL ext, 3=void, 4=voidFunc, 5=bool, 6=u32, 7=i32
    MOVE 1 TO ID-MAIN.
    MOVE 2 TO ID-EXT.
    MOVE 3 TO ID-VOID.
    MOVE 4 TO ID-VFUNC.
    MOVE 5 TO ID-BOOL.
    MOVE 6 TO ID-U32.
    MOVE 7 TO ID-I32.
    MOVE 8 TO NEXT-ID.

    MOVE 2 TO CUR-STRM.
    MOVE 19 TO W-OP.
    MOVE ID-VOID TO W-A0.
    PERFORM EMIT-OP1.

    MOVE 33 TO W-OP.
    MOVE ID-VFUNC TO W-A0.
    MOVE ID-VOID TO W-A1.
    PERFORM EMIT-OP2.

    MOVE 20 TO W-OP.
    MOVE ID-BOOL TO W-A0.
    PERFORM EMIT-OP1.

    MOVE 21 TO W-OP.
    MOVE ID-U32 TO W-A0.
    MOVE 32 TO W-A1.
    MOVE 0 TO W-A2.
    PERFORM EMIT-OP3.

    MOVE 21 TO W-OP.
    MOVE ID-I32 TO W-A0.
    MOVE 32 TO W-A1.
    MOVE 1 TO W-A2.
    PERFORM EMIT-OP3.

    MOVE 0 TO TOK-POS.
    MOVE 0 TO CUR-SEC.
    MOVE 999999 TO CUR-REC-SYM.
    PERFORM PEEK-TOK.

    PERFORM UNTIL TK-KIND = 0 OR TK-KIND = 103 OR ERR-CODE <> 0
        IF TK-KIND = 116
            *> LOCAL-SIZE IS ( X , Y , Z )
            PERFORM ADV-TOK
            IF TK-KIND = 117
                PERFORM ADV-TOK
            END-IF
            IF TK-KIND = 11
                PERFORM ADV-TOK
            END-IF
            MOVE TK-VAL TO LOC-X
            PERFORM ADV-TOK
            IF TK-KIND = 13
                PERFORM ADV-TOK
            END-IF
            MOVE TK-VAL TO LOC-Y
            PERFORM ADV-TOK
            IF TK-KIND = 13
                PERFORM ADV-TOK
            END-IF
            MOVE TK-VAL TO LOC-Z
            PERFORM ADV-TOK
            IF TK-KIND = 12
                PERFORM ADV-TOK
            END-IF
        ELSE
            IF TK-KIND = 108 AND NX-KIND = 111
                MOVE 1 TO CUR-SEC
                PERFORM ADV-TOK
                PERFORM ADV-TOK
            ELSE
                IF TK-KIND = 109 AND NX-KIND = 111
                    MOVE 2 TO CUR-SEC
                    PERFORM ADV-TOK
                    PERFORM ADV-TOK
                ELSE
                    IF TK-KIND = 110 AND NX-KIND = 111
                        MOVE 3 TO CUR-SEC
                        PERFORM ADV-TOK
                        PERFORM ADV-TOK
                    ELSE
                        IF TK-KIND = 2 AND CUR-SEC <> 0
                            PERFORM PARSE-DATA-ITEM
                        ELSE
                            PERFORM ADV-TOK
                        END-IF
                    END-IF
                END-IF
            END-IF
        END-IF
    END-PERFORM.

    IF ERR-CODE = 0
        PERFORM EMIT-ALL-TYPES-AND-VARS
    END-IF.

PARSE-DATA-ITEM.
    MOVE TK-VAL TO TMP-A.
    PERFORM ADV-TOK.
    MOVE TK-HASH TO TMP-B.
    PERFORM ADV-TOK.
    *> TMP-A = level, TMP-B = nameHash
    *> TMP-C = baseType (0=none, 1=U, 2=I, 3=B, 4=PTR)
    *> TMP-D = ptrTargetHash
    *> TMP-E = isBased
    *> TMP-F = occursCount (0=scalar, >0=fixed, 999999=unbounded)
    *> TMP-G = hasInit (0/1), TMP-H = initVal
    MOVE 0 TO TMP-C.
    MOVE 0 TO TMP-D.
    MOVE 0 TO TMP-E.
    MOVE 0 TO TMP-F.
    MOVE 0 TO TMP-G.
    MOVE 0 TO TMP-H.

    PERFORM UNTIL TK-KIND = 10 OR TK-KIND = 0
        EVALUATE TK-KIND
            WHEN 125
                *> PIC U|I|B
                PERFORM ADV-TOK
                EVALUATE TK-KIND
                    WHEN 126 MOVE 1 TO TMP-C
                    WHEN 127 MOVE 2 TO TMP-C
                    WHEN 128 MOVE 3 TO TMP-C
                    WHEN OTHER MOVE 1 TO TMP-C
                END-EVALUATE
                PERFORM ADV-TOK
            WHEN 129
                *> USAGE [IS] POINTER TO <target>
                PERFORM ADV-TOK
                IF TK-KIND = 117
                    PERFORM ADV-TOK
                END-IF
                IF TK-KIND = 130
                    PERFORM ADV-TOK
                    MOVE 4 TO TMP-C
                    MOVE 1 TO USES-BDA
                    IF TK-KIND = 120
                        PERFORM ADV-TOK
                        MOVE TK-HASH TO TMP-D
                        PERFORM ADV-TOK
                    END-IF
                END-IF
            WHEN 124
                *> BASED
                MOVE 1 TO TMP-E
                MOVE 1 TO USES-BDA
                PERFORM ADV-TOK
            WHEN 131
                *> OCCURS <N|UNBOUNDED> TIMES
                PERFORM ADV-TOK
                IF TK-KIND = 132
                    MOVE 999999 TO TMP-F
                ELSE
                    MOVE TK-VAL TO TMP-F
                END-IF
                PERFORM ADV-TOK
                IF TK-KIND = 133
                    PERFORM ADV-TOK
                END-IF
            WHEN 134
                *> VALUE <int>
                PERFORM ADV-TOK
                MOVE 1 TO TMP-G
                IF TK-KIND = 21
                    PERFORM ADV-TOK
                    COMPUTE TMP-H = 0 - TK-VAL
                ELSE
                    MOVE TK-VAL TO TMP-H
                END-IF
                PERFORM ADV-TOK
            WHEN OTHER
                PERFORM ADV-TOK
        END-EVALUATE
    END-PERFORM.
    IF TK-KIND = 10
        PERFORM ADV-TOK
    END-IF.

    *> Store symbol in SYM-BUF
    *> FILE SECTION (1): 05 items are PushConstant members (kind=2)
    *> LINKAGE SECTION (2): 01 BASED is kind=3, 05 items are kind=4 (parent=CUR-REC-SYM)
    *> WORKING-STORAGE (3): 01 items are Private vars (kind=1)
    IF CUR-SEC = 1
        IF TMP-A > 1 AND TMP-C <> 0
            COMPUTE TMP-J = SYM-COUNT * 8
            MOVE TMP-B TO SYM-W(TMP-J) OF SYM-BUF
            COMPUTE TMP-K = TMP-J + 1
            MOVE 2 TO SYM-W(TMP-K) OF SYM-BUF
            COMPUTE TMP-K = TMP-J + 2
            MOVE TMP-C TO SYM-W(TMP-K) OF SYM-BUF
            COMPUTE TMP-K = TMP-J + 3
            MOVE TMP-D TO SYM-W(TMP-K) OF SYM-BUF
            COMPUTE TMP-K = TMP-J + 4
            MOVE 0 TO SYM-W(TMP-K) OF SYM-BUF
            COMPUTE TMP-K = TMP-J + 5
            MOVE 0 TO SYM-W(TMP-K) OF SYM-BUF
            COMPUTE TMP-K = TMP-J + 6
            MOVE 0 TO SYM-W(TMP-K) OF SYM-BUF
            COMPUTE TMP-K = TMP-J + 7
            MOVE TMP-F TO SYM-W(TMP-K) OF SYM-BUF
            COMPUTE SYM-COUNT = SYM-COUNT + 1
        END-IF
    ELSE
        IF CUR-SEC = 2
            IF TMP-A = 1 AND TMP-E = 1
                MOVE SYM-COUNT TO CUR-REC-SYM
                COMPUTE TMP-J = SYM-COUNT * 8
                MOVE TMP-B TO SYM-W(TMP-J) OF SYM-BUF
                COMPUTE TMP-K = TMP-J + 1
                MOVE 3 TO SYM-W(TMP-K) OF SYM-BUF
                COMPUTE TMP-K = TMP-J + 2
                MOVE 0 TO SYM-W(TMP-K) OF SYM-BUF
                COMPUTE TMP-K = TMP-J + 3
                MOVE 999999 TO SYM-W(TMP-K) OF SYM-BUF
                COMPUTE TMP-K = TMP-J + 4
                MOVE 0 TO SYM-W(TMP-K) OF SYM-BUF
                COMPUTE TMP-K = TMP-J + 5
                MOVE 0 TO SYM-W(TMP-K) OF SYM-BUF
                COMPUTE TMP-K = TMP-J + 6
                MOVE 0 TO SYM-W(TMP-K) OF SYM-BUF
                COMPUTE TMP-K = TMP-J + 7
                MOVE 0 TO SYM-W(TMP-K) OF SYM-BUF
                COMPUTE SYM-COUNT = SYM-COUNT + 1
            ELSE
                IF TMP-A > 1 AND CUR-REC-SYM <> 999999 AND TMP-C <> 0
                    COMPUTE TMP-J = SYM-COUNT * 8
                    MOVE TMP-B TO SYM-W(TMP-J) OF SYM-BUF
                    COMPUTE TMP-K = TMP-J + 1
                    MOVE 4 TO SYM-W(TMP-K) OF SYM-BUF
                    COMPUTE TMP-K = TMP-J + 2
                    MOVE TMP-C TO SYM-W(TMP-K) OF SYM-BUF
                    COMPUTE TMP-K = TMP-J + 3
                    MOVE CUR-REC-SYM TO SYM-W(TMP-K) OF SYM-BUF
                    COMPUTE TMP-K = TMP-J + 4
                    MOVE TMP-D TO SYM-W(TMP-K) OF SYM-BUF
                    COMPUTE TMP-K = TMP-J + 5
                    MOVE 0 TO SYM-W(TMP-K) OF SYM-BUF
                    COMPUTE TMP-K = TMP-J + 6
                    MOVE 0 TO SYM-W(TMP-K) OF SYM-BUF
                    COMPUTE TMP-K = TMP-J + 7
                    MOVE TMP-F TO SYM-W(TMP-K) OF SYM-BUF
                    COMPUTE SYM-COUNT = SYM-COUNT + 1
                END-IF
            END-IF
        ELSE
            IF CUR-SEC = 3 AND TMP-C <> 0
                COMPUTE TMP-J = SYM-COUNT * 8
                MOVE TMP-B TO SYM-W(TMP-J) OF SYM-BUF
                COMPUTE TMP-K = TMP-J + 1
                MOVE 1 TO SYM-W(TMP-K) OF SYM-BUF
                COMPUTE TMP-K = TMP-J + 2
                MOVE TMP-C TO SYM-W(TMP-K) OF SYM-BUF
                COMPUTE TMP-K = TMP-J + 3
                MOVE TMP-D TO SYM-W(TMP-K) OF SYM-BUF
                COMPUTE TMP-K = TMP-J + 4
                MOVE TMP-G TO SYM-W(TMP-K) OF SYM-BUF
                COMPUTE TMP-K = TMP-J + 5
                MOVE TMP-H TO SYM-W(TMP-K) OF SYM-BUF
                COMPUTE TMP-K = TMP-J + 6
                MOVE 0 TO SYM-W(TMP-K) OF SYM-BUF
                COMPUTE TMP-K = TMP-J + 7
                MOVE TMP-F TO SYM-W(TMP-K) OF SYM-BUF
                COMPUTE SYM-COUNT = SYM-COUNT + 1
            END-IF
        END-IF
    END-IF.

EMIT-ALL-TYPES-AND-VARS.
    *> 1. Emit BASED records (kind = 3)
    MOVE 0 TO TMP-D.
    PERFORM UNTIL TMP-D >= SYM-COUNT OR ERR-CODE <> 0
        COMPUTE TMP-J = TMP-D * 8 + 1
        IF SYM-W(TMP-J) OF SYM-BUF = 3
            MOVE 0 TO MB-CNT
            MOVE 0 TO TMP-E
            MOVE 0 TO TMP-F
            *> TMP-F = current byte offset
            PERFORM UNTIL TMP-E >= SYM-COUNT
                COMPUTE TMP-J = TMP-E * 8
                COMPUTE TMP-K = TMP-J + 1
                IF SYM-W(TMP-K) OF SYM-BUF = 4
                    COMPUTE TMP-K = TMP-J + 3
                    IF SYM-W(TMP-K) OF SYM-BUF = TMP-D
                        COMPUTE TMP-K = TMP-J + 2
                        MOVE SYM-W(TMP-K) OF SYM-BUF TO TMP-A
                        COMPUTE TMP-K = TMP-J + 4
                        MOVE SYM-W(TMP-K) OF SYM-BUF TO TMP-B
                        PERFORM GET-SCALAR-TYPE
                        *> TMP-C = element type ID
                        MOVE 4 TO TMP-G
                        IF TMP-A = 4
                            MOVE 8 TO TMP-G
                        END-IF
                        COMPUTE TMP-K = TMP-J + 7
                        MOVE SYM-W(TMP-K) OF SYM-BUF TO TMP-H
                        IF TMP-H = 999999
                            *> OpTypeRuntimeArray
                            MOVE NEXT-ID TO TMP-I
                            COMPUTE NEXT-ID = NEXT-ID + 1
                            MOVE 2 TO CUR-STRM
                            MOVE 29 TO W-OP
                            MOVE TMP-I TO W-A0
                            MOVE TMP-C TO W-A1
                            PERFORM EMIT-OP2
                            MOVE 1 TO CUR-STRM
                            MOVE 71 TO W-OP
                            MOVE TMP-I TO W-A0
                            MOVE 6 TO W-A1
                            MOVE TMP-G TO W-A2
                            PERFORM EMIT-OP3
                            MOVE TMP-I TO TMP-C
                        ELSE
                            IF TMP-H > 0
                                *> OpTypeArray
                                MOVE ID-U32 TO C-TYPE
                                MOVE TMP-H TO C-VAL
                                PERFORM GET-CONST
                                MOVE NEXT-ID TO TMP-I
                                COMPUTE NEXT-ID = NEXT-ID + 1
                                MOVE 2 TO CUR-STRM
                                MOVE 28 TO W-OP
                                MOVE TMP-I TO W-A0
                                MOVE TMP-C TO W-A1
                                MOVE C-RES TO W-A2
                                PERFORM EMIT-OP3
                                MOVE 1 TO CUR-STRM
                                MOVE 71 TO W-OP
                                MOVE TMP-I TO W-A0
                                MOVE 6 TO W-A1
                                MOVE TMP-G TO W-A2
                                PERFORM EMIT-OP3
                                MOVE TMP-I TO TMP-C
                            END-IF
                        END-IF
                        *> Align offset TMP-F to TMP-G
                        IF TMP-G = 8
                            IF (TMP-F MOD 8) <> 0
                                COMPUTE TMP-F = TMP-F + (8 - (TMP-F MOD 8))
                            END-IF
                        END-IF
                        MOVE TMP-C TO MB-TID(MB-CNT)
                        MOVE TMP-E TO MB-SYM(MB-CNT)
                        MOVE TMP-F TO MB-OFF(MB-CNT)
                        MOVE TMP-G TO MB-ALN(MB-CNT)
                        *> Store member typeId (+5) and memberIdx (+6)
                        COMPUTE TMP-K = TMP-E * 8 + 5
                        MOVE TMP-C TO SYM-W(TMP-K) OF SYM-BUF
                        COMPUTE TMP-K = TMP-E * 8 + 6
                        MOVE MB-CNT TO SYM-W(TMP-K) OF SYM-BUF
                        COMPUTE MB-CNT = MB-CNT + 1
                        IF TMP-H = 0
                            COMPUTE TMP-F = TMP-F + TMP-G
                        ELSE
                            IF TMP-H <> 999999
                                COMPUTE TMP-F = TMP-F + TMP-G * TMP-H
                            END-IF
                        END-IF
                    END-IF
                END-IF
                COMPUTE TMP-E = TMP-E + 1
            END-PERFORM

            *> Emit OpTypeStruct for BASED record
            MOVE NEXT-ID TO TMP-G
            COMPUTE NEXT-ID = NEXT-ID + 1
            MOVE 2 TO CUR-STRM
            COMPUTE W-WORD = ((MB-CNT + 2) BIT-LSHIFT 16) BIT-OR 30
            PERFORM EMIT-WORD
            MOVE TMP-G TO W-WORD
            PERFORM EMIT-WORD
            MOVE 0 TO TMP-E
            PERFORM UNTIL TMP-E >= MB-CNT
                MOVE MB-TID(TMP-E) TO W-WORD
                PERFORM EMIT-WORD
                COMPUTE TMP-E = TMP-E + 1
            END-PERFORM

            *> Block + Offset decorations
            MOVE 1 TO CUR-STRM
            MOVE 71 TO W-OP
            MOVE TMP-G TO W-A0
            MOVE 2 TO W-A1
            PERFORM EMIT-OP2
            MOVE 0 TO TMP-E
            PERFORM UNTIL TMP-E >= MB-CNT
                MOVE 72 TO W-OP
                MOVE TMP-G TO W-A0
                MOVE TMP-E TO W-A1
                MOVE 35 TO W-A2
                MOVE MB-OFF(TMP-E) TO W-A3
                PERFORM EMIT-OP4
                COMPUTE TMP-E = TMP-E + 1
            END-PERFORM

            *> PhysicalStorageBuffer pointer type (SC = 5349)
            MOVE TMP-G TO PT-BASE
            MOVE 5349 TO PT-SC
            PERFORM GET-PTR-TYPE
            MOVE PT-RES TO TMP-H

            *> Private backing variable (SC = 6)
            MOVE TMP-H TO PT-BASE
            MOVE 6 TO PT-SC
            PERFORM GET-PTR-TYPE
            MOVE NEXT-ID TO TMP-I
            COMPUTE NEXT-ID = NEXT-ID + 1
            MOVE 2 TO CUR-STRM
            MOVE 59 TO W-OP
            MOVE PT-RES TO W-A0
            MOVE TMP-I TO W-A1
            MOVE 6 TO W-A2
            PERFORM EMIT-OP3

            *> Save varId (+4), physPtrTypeId (+5), structTypeId (+6)
            COMPUTE TMP-K = TMP-D * 8 + 4
            MOVE TMP-I TO SYM-W(TMP-K) OF SYM-BUF
            COMPUTE TMP-K = TMP-D * 8 + 5
            MOVE TMP-H TO SYM-W(TMP-K) OF SYM-BUF
            COMPUTE TMP-K = TMP-D * 8 + 6
            MOVE TMP-G TO SYM-W(TMP-K) OF SYM-BUF
        END-IF
        COMPUTE TMP-D = TMP-D + 1
    END-PERFORM.

    *> 2. Emit PushConstant block (kind = 2)
    MOVE 0 TO MB-CNT.
    MOVE 0 TO TMP-F.
    MOVE 0 TO TMP-E.
    PERFORM UNTIL TMP-E >= SYM-COUNT OR ERR-CODE <> 0
        COMPUTE TMP-J = TMP-E * 8
        COMPUTE TMP-K = TMP-J + 1
        IF SYM-W(TMP-K) OF SYM-BUF = 2
            COMPUTE TMP-K = TMP-J + 2
            MOVE SYM-W(TMP-K) OF SYM-BUF TO TMP-A
            COMPUTE TMP-K = TMP-J + 3
            MOVE SYM-W(TMP-K) OF SYM-BUF TO TMP-B
            PERFORM GET-SCALAR-TYPE
            MOVE 4 TO TMP-G
            IF TMP-A = 4
                MOVE 8 TO TMP-G
            END-IF
            IF TMP-G = 8
                IF (TMP-F MOD 8) <> 0
                    COMPUTE TMP-F = TMP-F + (8 - (TMP-F MOD 8))
                END-IF
            END-IF
            MOVE TMP-C TO MB-TID(MB-CNT)
            MOVE TMP-E TO MB-SYM(MB-CNT)
            MOVE TMP-F TO MB-OFF(MB-CNT)
            COMPUTE TMP-K = TMP-E * 8 + 5
            MOVE TMP-C TO SYM-W(TMP-K) OF SYM-BUF
            COMPUTE TMP-K = TMP-E * 8 + 6
            MOVE MB-CNT TO SYM-W(TMP-K) OF SYM-BUF
            COMPUTE MB-CNT = MB-CNT + 1
            COMPUTE TMP-F = TMP-F + TMP-G
        END-IF
        COMPUTE TMP-E = TMP-E + 1
    END-PERFORM.

    IF MB-CNT > 0
        MOVE NEXT-ID TO ID-PUSH-BLK
        COMPUTE NEXT-ID = NEXT-ID + 1
        MOVE 2 TO CUR-STRM
        COMPUTE W-WORD = ((MB-CNT + 2) BIT-LSHIFT 16) BIT-OR 30
        PERFORM EMIT-WORD
        MOVE ID-PUSH-BLK TO W-WORD
        PERFORM EMIT-WORD
        MOVE 0 TO TMP-E
        PERFORM UNTIL TMP-E >= MB-CNT
            MOVE MB-TID(TMP-E) TO W-WORD
            PERFORM EMIT-WORD
            COMPUTE TMP-E = TMP-E + 1
        END-PERFORM

        MOVE 1 TO CUR-STRM
        MOVE 71 TO W-OP
        MOVE ID-PUSH-BLK TO W-A0
        MOVE 2 TO W-A1
        PERFORM EMIT-OP2
        MOVE 0 TO TMP-E
        PERFORM UNTIL TMP-E >= MB-CNT
            MOVE 72 TO W-OP
            MOVE ID-PUSH-BLK TO W-A0
            MOVE TMP-E TO W-A1
            MOVE 35 TO W-A2
            MOVE MB-OFF(TMP-E) TO W-A3
            PERFORM EMIT-OP4
            COMPUTE TMP-E = TMP-E + 1
        END-PERFORM

        *> PushConstant storage class = 9
        MOVE ID-PUSH-BLK TO PT-BASE
        MOVE 9 TO PT-SC
        PERFORM GET-PTR-TYPE
        MOVE NEXT-ID TO ID-PUSH-VAR
        COMPUTE NEXT-ID = NEXT-ID + 1
        MOVE 2 TO CUR-STRM
        MOVE 59 TO W-OP
        MOVE PT-RES TO W-A0
        MOVE ID-PUSH-VAR TO W-A1
        MOVE 9 TO W-A2
        PERFORM EMIT-OP3
    END-IF.

    *> 3. Emit WORKING-STORAGE Private variables (kind = 1)
    MOVE 0 TO TMP-E.
    PERFORM UNTIL TMP-E >= SYM-COUNT OR ERR-CODE <> 0
        COMPUTE TMP-J = TMP-E * 8
        COMPUTE TMP-K = TMP-J + 1
        IF SYM-W(TMP-K) OF SYM-BUF = 1
            COMPUTE TMP-K = TMP-J + 2
            MOVE SYM-W(TMP-K) OF SYM-BUF TO TMP-A
            COMPUTE TMP-K = TMP-J + 3
            MOVE SYM-W(TMP-K) OF SYM-BUF TO TMP-B
            PERFORM GET-SCALAR-TYPE
            *> Save hasInit (+4) and initVal (+5) before overwriting
            COMPUTE TMP-K = TMP-J + 4
            MOVE SYM-W(TMP-K) OF SYM-BUF TO TMP-G
            COMPUTE TMP-K = TMP-J + 5
            MOVE SYM-W(TMP-K) OF SYM-BUF TO TMP-H
            COMPUTE TMP-K = TMP-J + 7
            MOVE SYM-W(TMP-K) OF SYM-BUF TO TMP-F
            IF TMP-F > 0
                MOVE ID-U32 TO C-TYPE
                MOVE TMP-F TO C-VAL
                PERFORM GET-CONST
                MOVE NEXT-ID TO TMP-I
                COMPUTE NEXT-ID = NEXT-ID + 1
                MOVE 2 TO CUR-STRM
                MOVE 28 TO W-OP
                MOVE TMP-I TO W-A0
                MOVE TMP-C TO W-A1
                MOVE C-RES TO W-A2
                PERFORM EMIT-OP3
                MOVE TMP-I TO TMP-C
            END-IF
            MOVE TMP-C TO PT-BASE
            MOVE 6 TO PT-SC
            PERFORM GET-PTR-TYPE
            MOVE NEXT-ID TO TMP-I
            COMPUTE NEXT-ID = NEXT-ID + 1
            IF TMP-G = 1 AND TMP-F = 0
                MOVE TMP-C TO C-TYPE
                MOVE TMP-H TO C-VAL
                PERFORM GET-CONST
                MOVE 2 TO CUR-STRM
                MOVE 59 TO W-OP
                MOVE PT-RES TO W-A0
                MOVE TMP-I TO W-A1
                MOVE 6 TO W-A2
                MOVE C-RES TO W-A3
                PERFORM EMIT-OP4
            ELSE
                MOVE 2 TO CUR-STRM
                MOVE 59 TO W-OP
                MOVE PT-RES TO W-A0
                MOVE TMP-I TO W-A1
                MOVE 6 TO W-A2
                PERFORM EMIT-OP3
            END-IF
            COMPUTE TMP-K = TMP-J + 4
            MOVE TMP-I TO SYM-W(TMP-K) OF SYM-BUF
            COMPUTE TMP-K = TMP-J + 5
            MOVE TMP-C TO SYM-W(TMP-K) OF SYM-BUF
        END-IF
        COMPUTE TMP-E = TMP-E + 1
    END-PERFORM.

*> Prescan PROCEDURE DIVISION to register every paragraph name + allocate function IDs
PRESCAN-PARAS.
    *> Skip PROCEDURE DIVISION .
    IF TK-KIND = 103
        PERFORM ADV-TOK
    END-IF.
    IF TK-KIND = 104
        PERFORM ADV-TOK
    END-IF.
    IF TK-KIND = 10
        PERFORM ADV-TOK
    END-IF.

    MOVE TOK-POS TO TMP-D.
    MOVE 0 TO PARA-COUNT.
    MOVE 1 TO TMP-E.
    *> TMP-E = 1 iff previous token ended a statement/header (., END-IF, END-EVALUATE, END-PERFORM, GOBACK)
    PERFORM UNTIL TK-KIND = 0
        IF TMP-E = 1 AND TK-KIND = 1 AND NX-KIND = 10
            COMPUTE TMP-J = SYM-COUNT * 8
            MOVE TK-HASH TO SYM-W(TMP-J) OF SYM-BUF
            COMPUTE TMP-K = TMP-J + 1
            MOVE 5 TO SYM-W(TMP-K) OF SYM-BUF
            COMPUTE TMP-K = TMP-J + 2
            MOVE 0 TO SYM-W(TMP-K) OF SYM-BUF
            COMPUTE TMP-K = TMP-J + 3
            MOVE 999999 TO SYM-W(TMP-K) OF SYM-BUF
            COMPUTE TMP-K = TMP-J + 4
            IF PARA-COUNT = 0
                MOVE ID-MAIN TO SYM-W(TMP-K) OF SYM-BUF
            ELSE
                MOVE NEXT-ID TO SYM-W(TMP-K) OF SYM-BUF
                COMPUTE NEXT-ID = NEXT-ID + 1
            END-IF
            COMPUTE TMP-K = TMP-J + 5
            MOVE TOK-POS TO SYM-W(TMP-K) OF SYM-BUF
            COMPUTE SYM-COUNT = SYM-COUNT + 1
            COMPUTE PARA-COUNT = PARA-COUNT + 1
            PERFORM ADV-TOK
            PERFORM ADV-TOK
            MOVE 1 TO TMP-E
        ELSE
            IF TK-KIND = 10 OR TK-KIND = 142 OR TK-KIND = 146 OR TK-KIND = 149 OR TK-KIND = 150
                MOVE 1 TO TMP-E
            ELSE
                MOVE 0 TO TMP-E
            END-IF
            PERFORM ADV-TOK
        END-IF
    END-PERFORM.
    MOVE TMP-D TO TOK-POS.
    PERFORM PEEK-TOK.

*> Emit capStream: Capability, Extension, ExtInstImport, MemoryModel, EntryPoint, ExecutionMode
EMIT-HEADER-STREAMS.
    MOVE 0 TO CUR-STRM.
    *> OpCapability Shader (1)
    MOVE 17 TO W-OP.
    MOVE 1 TO W-A0.
    PERFORM EMIT-OP1.

    IF USES-BDA = 1
        *> OpCapability PhysicalStorageBufferAddresses (5347)
        MOVE 17 TO W-OP
        MOVE 5347 TO W-A0
        PERFORM EMIT-OP1
        *> OpExtension "SPV_KHR_physical_storage_buffer" (1 + 8 = 9 words)
        COMPUTE W-WORD = (9 BIT-LSHIFT 16) BIT-OR 10
        PERFORM EMIT-WORD
        MOVE 1599492179 TO W-WORD
        PERFORM EMIT-WORD
        MOVE 1599227979 TO W-WORD
        PERFORM EMIT-WORD
        MOVE 1937336432 TO W-WORD
        PERFORM EMIT-WORD
        MOVE 1818321769 TO W-WORD
        PERFORM EMIT-WORD
        MOVE 1869902687 TO W-WORD
        PERFORM EMIT-WORD
        MOVE 1701273970 TO W-WORD
        PERFORM EMIT-WORD
        MOVE 1718968927 TO W-WORD
        PERFORM EMIT-WORD
        MOVE 7497062 TO W-WORD
        PERFORM EMIT-WORD
    END-IF.

    *> OpExtInstImport %2 "GLSL.std.450" (1 + 1 + 4 = 6 words)
    COMPUTE W-WORD = (6 BIT-LSHIFT 16) BIT-OR 11.
    PERFORM EMIT-WORD.
    MOVE ID-EXT TO W-WORD.
    PERFORM EMIT-WORD.
    MOVE 1280527431 TO W-WORD.
    PERFORM EMIT-WORD.
    MOVE 1685353262 TO W-WORD.
    PERFORM EMIT-WORD.
    MOVE 808793134 TO W-WORD.
    PERFORM EMIT-WORD.
    MOVE 0 TO W-WORD.
    PERFORM EMIT-WORD.

    *> OpMemoryModel (PhysicalStorageBuffer64=5348 or Logical=0, GLSL450=1)
    MOVE 14 TO W-OP.
    IF USES-BDA = 1
        MOVE 5348 TO W-A0
    ELSE
        MOVE 0 TO W-A0
    END-IF.
    MOVE 1 TO W-A1.
    PERFORM EMIT-OP2.

    *> OpEntryPoint GLCompute(5) %ID-MAIN "MAIN"
    MOVE 15 TO W-OP.
    MOVE 5 TO W-A0.
    MOVE ID-MAIN TO W-A1.
    MOVE 1313423693 TO W-A2.
    MOVE 0 TO W-A3.
    PERFORM EMIT-OP4.

    *> OpExecutionMode %ID-MAIN LocalSize(17) X Y Z
    MOVE 16 TO W-OP.
    MOVE ID-MAIN TO W-A0.
    MOVE 17 TO W-A1.
    MOVE LOC-X TO W-A2.
    MOVE LOC-Y TO W-A3.
    MOVE LOC-Z TO W-A4.
    PERFORM EMIT-OP5.

*> ============================================================================
*> PASS 3: PROCEDURE CODEGEN (LOAD/STORE, LVALUE, SHUNTING-YARD EXPR, CONTROL FLOW)
*> ============================================================================
EMIT-LOAD.
    *> Inputs: LD-TY=valType, LD-PTR=ptrId, LD-SC=storageClass, LD-ALN=align
    *> Output: LD-RES=loadedValId
    MOVE NEXT-ID TO LD-RES.
    COMPUTE NEXT-ID = NEXT-ID + 1.
    MOVE 3 TO CUR-STRM.
    IF LD-SC = 5349
        MOVE 61 TO W-OP
        MOVE LD-TY TO W-A0
        MOVE LD-RES TO W-A1
        MOVE LD-PTR TO W-A2
        MOVE 2 TO W-A3
        MOVE LD-ALN TO W-A4
        PERFORM EMIT-OP5
    ELSE
        MOVE 61 TO W-OP
        MOVE LD-TY TO W-A0
        MOVE LD-RES TO W-A1
        MOVE LD-PTR TO W-A2
        PERFORM EMIT-OP3
    END-IF.

EMIT-STORE.
    *> Inputs: ST-PTR=ptrId, ST-VAL=valId, ST-SC=storageClass, ST-ALN=align
    MOVE 3 TO CUR-STRM.
    IF ST-SC = 5349
        MOVE 62 TO W-OP
        MOVE ST-PTR TO W-A0
        MOVE ST-VAL TO W-A1
        MOVE 2 TO W-A2
        MOVE ST-ALN TO W-A3
        PERFORM EMIT-OP4
    ELSE
        MOVE 62 TO W-OP
        MOVE ST-PTR TO W-A0
        MOVE ST-VAL TO W-A1
        PERFORM EMIT-OP2
    END-IF.

*> Reduce top operator on OP-STK (binary or unary)
REDUCE-ONE-OP.
    COMPUTE OP-SP = OP-SP - 1.
    MOVE OP-STK(OP-SP) TO RED-OP.

    IF RED-OP = 12 OR RED-OP = 50 OR RED-OP = 51
        *> Unary ops: 12=NOT, 50=negate, 51=BIT-NOT
        COMPUTE VAL-SP = VAL-SP - 1
        MOVE VAL-ID(VAL-SP) TO EX-L-ID
        MOVE VAL-TY(VAL-SP) TO EX-L-TY
        MOVE NEXT-ID TO EX-OUT-ID
        COMPUTE NEXT-ID = NEXT-ID + 1
        MOVE EX-L-TY TO EX-OUT-TY
        MOVE 3 TO CUR-STRM
        EVALUATE RED-OP
            WHEN 12
                MOVE 168 TO W-OP
                MOVE ID-BOOL TO EX-OUT-TY
            WHEN 50
                MOVE 126 TO W-OP
            WHEN 51
                MOVE 200 TO W-OP
        END-EVALUATE
        MOVE EX-OUT-TY TO W-A0
        MOVE EX-OUT-ID TO W-A1
        MOVE EX-L-ID TO W-A2
        PERFORM EMIT-OP3
        MOVE EX-OUT-ID TO VAL-ID(VAL-SP)
        MOVE EX-OUT-TY TO VAL-TY(VAL-SP)
        COMPUTE VAL-SP = VAL-SP + 1
    ELSE
        *> Binary ops
        COMPUTE VAL-SP = VAL-SP - 1
        MOVE VAL-ID(VAL-SP) TO EX-R-ID
        MOVE VAL-TY(VAL-SP) TO EX-R-TY
        COMPUTE VAL-SP = VAL-SP - 1
        MOVE VAL-ID(VAL-SP) TO EX-L-ID
        MOVE VAL-TY(VAL-SP) TO EX-L-TY
        *> Bitcast right operand if INT/UINT mismatch
        IF EX-L-TY <> EX-R-TY AND (EX-L-TY = ID-U32 OR EX-L-TY = ID-I32) AND (EX-R-TY = ID-U32 OR EX-R-TY = ID-I32)
            MOVE NEXT-ID TO TMP-A
            COMPUTE NEXT-ID = NEXT-ID + 1
            MOVE 3 TO CUR-STRM
            MOVE 124 TO W-OP
            MOVE EX-L-TY TO W-A0
            MOVE TMP-A TO W-A1
            MOVE EX-R-ID TO W-A2
            PERFORM EMIT-OP3
            MOVE TMP-A TO EX-R-ID
            MOVE EX-L-TY TO EX-R-TY
        END-IF
        MOVE NEXT-ID TO EX-OUT-ID
        COMPUTE NEXT-ID = NEXT-ID + 1
        MOVE EX-L-TY TO EX-OUT-TY
        MOVE 3 TO CUR-STRM
        EVALUATE RED-OP
            WHEN 10
                MOVE 166 TO W-OP
                MOVE ID-BOOL TO EX-OUT-TY
            WHEN 11
                MOVE 167 TO W-OP
                MOVE ID-BOOL TO EX-OUT-TY
            WHEN 20
                MOVE 170 TO W-OP
                MOVE ID-BOOL TO EX-OUT-TY
            WHEN 21
                MOVE 171 TO W-OP
                MOVE ID-BOOL TO EX-OUT-TY
            WHEN 22
                MOVE 177 TO W-OP
                MOVE ID-BOOL TO EX-OUT-TY
            WHEN 23
                MOVE 173 TO W-OP
                MOVE ID-BOOL TO EX-OUT-TY
            WHEN 24
                MOVE 179 TO W-OP
                MOVE ID-BOOL TO EX-OUT-TY
            WHEN 25
                MOVE 175 TO W-OP
                MOVE ID-BOOL TO EX-OUT-TY
            WHEN 30 MOVE 199 TO W-OP
            WHEN 31 MOVE 197 TO W-OP
            WHEN 32 MOVE 198 TO W-OP
            WHEN 33 MOVE 196 TO W-OP
            WHEN 34 MOVE 194 TO W-OP
            WHEN 40 MOVE 128 TO W-OP
            WHEN 41 MOVE 130 TO W-OP
            WHEN 42 MOVE 132 TO W-OP
            WHEN 43
                IF EX-L-TY = ID-U32
                    MOVE 134 TO W-OP
                ELSE
                    MOVE 135 TO W-OP
                END-IF
            WHEN 44
                IF EX-L-TY = ID-U32
                    MOVE 137 TO W-OP
                ELSE
                    MOVE 138 TO W-OP
                END-IF
        END-EVALUATE
        MOVE EX-OUT-TY TO W-A0
        MOVE EX-OUT-ID TO W-A1
        MOVE EX-L-ID TO W-A2
        MOVE EX-R-ID TO W-A3
        PERFORM EMIT-OP4
        MOVE EX-OUT-ID TO VAL-ID(VAL-SP)
        MOVE EX-OUT-TY TO VAL-TY(VAL-SP)
        COMPUTE VAL-SP = VAL-SP + 1
    END-IF.

GET-OP-PREC.
    *> Input: TMP-A = op code -> Output: TMP-B = precedence
    MOVE 0 TO TMP-B.
    EVALUATE TMP-A
        WHEN 10 MOVE 1 TO TMP-B
        WHEN 11 MOVE 2 TO TMP-B
        WHEN 12 MOVE 3 TO TMP-B
        WHEN 20
        WHEN 21
        WHEN 22
        WHEN 23
        WHEN 24
        WHEN 25 MOVE 4 TO TMP-B
        WHEN 30
        WHEN 31
        WHEN 32 MOVE 5 TO TMP-B
        WHEN 33
        WHEN 34 MOVE 6 TO TMP-B
        WHEN 40
        WHEN 41 MOVE 7 TO TMP-B
        WHEN 42
        WHEN 43
        WHEN 44 MOVE 8 TO TMP-B
        WHEN 50
        WHEN 51 MOVE 9 TO TMP-B
    END-EVALUATE.

*> Iterative Shunting-Yard expression evaluator
*> Input: EX-EXPECT (expected type ID, or 0 for default ID-U32)
*> Output: EX-RES-ID, EX-RES-TY
EMIT-EXPR.
    MOVE 0 TO OP-SP.
    MOVE 0 TO VAL-SP.
    MOVE 0 TO EX-WANT-OP.
    MOVE 0 TO EX-DONE.

    PERFORM UNTIL EX-DONE = 1 OR ERR-CODE <> 0
        IF EX-WANT-OP = 0
            *> Expecting operand or prefix operator
            EVALUATE TK-KIND
                WHEN 2
                    *> Integer literal
                    IF EX-EXPECT <> 0
                        MOVE EX-EXPECT TO C-TYPE
                    ELSE
                        MOVE ID-U32 TO C-TYPE
                    END-IF
                    MOVE TK-VAL TO C-VAL
                    PERFORM GET-CONST
                    MOVE C-RES TO VAL-ID(VAL-SP)
                    MOVE C-TYPE TO VAL-TY(VAL-SP)
                    COMPUTE VAL-SP = VAL-SP + 1
                    PERFORM ADV-TOK
                    MOVE 1 TO EX-WANT-OP
                WHEN 21
                    *> Unary minus
                    MOVE 50 TO OP-STK(OP-SP)
                    COMPUTE OP-SP = OP-SP + 1
                    PERFORM ADV-TOK
                WHEN 153
                    *> Unary NOT
                    MOVE 12 TO OP-STK(OP-SP)
                    COMPUTE OP-SP = OP-SP + 1
                    PERFORM ADV-TOK
                WHEN 158
                    *> Unary BIT-NOT
                    MOVE 51 TO OP-STK(OP-SP)
                    COMPUTE OP-SP = OP-SP + 1
                    PERFORM ADV-TOK
                WHEN 11
                    *> '('
                    MOVE 1 TO OP-STK(OP-SP)
                    COMPUTE OP-SP = OP-SP + 1
                    PERFORM ADV-TOK
                WHEN 161
                    *> INT-TO-UINT (
                    MOVE 3 TO OP-STK(OP-SP)
                    COMPUTE OP-SP = OP-SP + 1
                    PERFORM ADV-TOK
                    IF TK-KIND = 11
                        PERFORM ADV-TOK
                    END-IF
                WHEN 162
                    *> UINT-TO-INT (
                    MOVE 4 TO OP-STK(OP-SP)
                    COMPUTE OP-SP = OP-SP + 1
                    PERFORM ADV-TOK
                    IF TK-KIND = 11
                        PERFORM ADV-TOK
                    END-IF
                WHEN 1
                    *> Identifier: ARR(...), FIELD OF REC, or VAR
                    MOVE TK-HASH TO EX-SYM
                    PERFORM ADV-TOK
                    IF TK-KIND = 11
                        *> Subscripted array: push SUBSCRIPT(2) onto OP-STK
                        MOVE 2 TO OP-STK(OP-SP)
                        MOVE EX-SYM TO OP-AUX(OP-SP)
                        COMPUTE OP-SP = OP-SP + 1
                        PERFORM ADV-TOK
                    ELSE
                        IF TK-KIND = 139
                            *> FIELD OF REC (PushConstant or BASED record)
                            PERFORM ADV-TOK
                            MOVE TK-HASH TO EX-PSYM
                            PERFORM ADV-TOK
                            *> Check if EX-PSYM is a BASED record (kind=3)
                            MOVE EX-PSYM TO FIND-HASH
                            MOVE 3 TO FIND-KIND
                            MOVE 999999 TO FIND-PARENT
                            PERFORM FIND-SYM
                            IF FIND-RES <> 999999
                                MOVE FIND-RES TO TMP-F
                                *> Find member EX-SYM of BASED record TMP-F
                                MOVE EX-SYM TO FIND-HASH
                                MOVE 4 TO FIND-KIND
                                MOVE TMP-F TO FIND-PARENT
                                PERFORM FIND-SYM
                                MOVE FIND-RES TO TMP-G
                                *> Load base ptr from BASED record varId (+4)
                                COMPUTE TMP-K = TMP-F * 8 + 4
                                MOVE SYM-W(TMP-K) OF SYM-BUF TO LD-PTR
                                COMPUTE TMP-K = TMP-F * 8 + 5
                                MOVE SYM-W(TMP-K) OF SYM-BUF TO LD-TY
                                MOVE 6 TO LD-SC
                                MOVE 8 TO LD-ALN
                                PERFORM EMIT-LOAD
                                MOVE LD-RES TO TMP-H
                                *> Member index const (i32)
                                MOVE ID-I32 TO C-TYPE
                                COMPUTE TMP-K = TMP-G * 8 + 6
                                MOVE SYM-W(TMP-K) OF SYM-BUF TO C-VAL
                                PERFORM GET-CONST
                                *> Member typeId (+5) and align
                                COMPUTE TMP-K = TMP-G * 8 + 5
                                MOVE SYM-W(TMP-K) OF SYM-BUF TO LD-TY
                                COMPUTE TMP-K = TMP-G * 8 + 2
                                MOVE 4 TO LD-ALN
                                IF SYM-W(TMP-K) OF SYM-BUF = 4
                                    MOVE 8 TO LD-ALN
                                END-IF
                                MOVE LD-TY TO PT-BASE
                                MOVE 5349 TO PT-SC
                                PERFORM GET-PTR-TYPE
                                MOVE NEXT-ID TO LD-PTR
                                COMPUTE NEXT-ID = NEXT-ID + 1
                                MOVE 3 TO CUR-STRM
                                MOVE 65 TO W-OP
                                MOVE PT-RES TO W-A0
                                MOVE LD-PTR TO W-A1
                                MOVE TMP-H TO W-A2
                                MOVE C-RES TO W-A3
                                PERFORM EMIT-OP4
                                MOVE 5349 TO LD-SC
                                PERFORM EMIT-LOAD
                                MOVE LD-RES TO VAL-ID(VAL-SP)
                                MOVE LD-TY TO VAL-TY(VAL-SP)
                                COMPUTE VAL-SP = VAL-SP + 1
                            ELSE
                                *> PushConstant member (kind=2)
                                MOVE EX-SYM TO FIND-HASH
                                MOVE 2 TO FIND-KIND
                                MOVE 999999 TO FIND-PARENT
                                PERFORM FIND-SYM
                                MOVE FIND-RES TO TMP-G
                                MOVE ID-I32 TO C-TYPE
                                COMPUTE TMP-K = TMP-G * 8 + 6
                                MOVE SYM-W(TMP-K) OF SYM-BUF TO C-VAL
                                PERFORM GET-CONST
                                COMPUTE TMP-K = TMP-G * 8 + 5
                                MOVE SYM-W(TMP-K) OF SYM-BUF TO LD-TY
                                MOVE LD-TY TO PT-BASE
                                MOVE 9 TO PT-SC
                                PERFORM GET-PTR-TYPE
                                MOVE NEXT-ID TO LD-PTR
                                COMPUTE NEXT-ID = NEXT-ID + 1
                                MOVE 3 TO CUR-STRM
                                MOVE 65 TO W-OP
                                MOVE PT-RES TO W-A0
                                MOVE LD-PTR TO W-A1
                                MOVE ID-PUSH-VAR TO W-A2
                                MOVE C-RES TO W-A3
                                PERFORM EMIT-OP4
                                MOVE 9 TO LD-SC
                                MOVE 4 TO LD-ALN
                                PERFORM EMIT-LOAD
                                MOVE LD-RES TO VAL-ID(VAL-SP)
                                MOVE LD-TY TO VAL-TY(VAL-SP)
                                COMPUTE VAL-SP = VAL-SP + 1
                            END-IF
                            MOVE 1 TO EX-WANT-OP
                        ELSE
                            *> Simple Private variable (kind=1)
                            MOVE EX-SYM TO FIND-HASH
                            MOVE 1 TO FIND-KIND
                            MOVE 999999 TO FIND-PARENT
                            PERFORM FIND-SYM
                            IF FIND-RES = 999999
                                MOVE 3 TO ERR-CODE
                                MOVE TK-LINE TO ERR-LINE
                                MOVE EX-SYM TO ERR-TOK
                            ELSE
                                COMPUTE TMP-K = FIND-RES * 8 + 4
                                MOVE SYM-W(TMP-K) OF SYM-BUF TO LD-PTR
                                COMPUTE TMP-K = FIND-RES * 8 + 5
                                MOVE SYM-W(TMP-K) OF SYM-BUF TO LD-TY
                                MOVE 6 TO LD-SC
                                MOVE 4 TO LD-ALN
                                PERFORM EMIT-LOAD
                                MOVE LD-RES TO VAL-ID(VAL-SP)
                                MOVE LD-TY TO VAL-TY(VAL-SP)
                                COMPUTE VAL-SP = VAL-SP + 1
                                MOVE 1 TO EX-WANT-OP
                            END-IF
                        END-IF
                    END-IF
                WHEN OTHER
                    MOVE 1 TO EX-DONE
            END-EVALUATE
        ELSE
            *> Expecting binary operator or ')'
            IF TK-KIND = 12
                *> Check if there is an open paren/subscript/conv on OP-STK
                MOVE 0 TO TMP-F
                MOVE 0 TO TMP-I
                PERFORM UNTIL TMP-I >= OP-SP OR TMP-F = 1
                    IF OP-STK(TMP-I) <= 4
                        MOVE 1 TO TMP-F
                    END-IF
                    COMPUTE TMP-I = TMP-I + 1
                END-PERFORM
                IF TMP-F = 0
                    MOVE 1 TO EX-DONE
                ELSE
                    PERFORM UNTIL OP-SP = 0 OR OP-STK(OP-SP - 1) <= 4
                        PERFORM REDUCE-ONE-OP
                    END-PERFORM
                    COMPUTE OP-SP = OP-SP - 1
                    MOVE OP-STK(OP-SP) TO EX-OP
                    MOVE OP-AUX(OP-SP) TO EX-SYM
                    PERFORM ADV-TOK
                    IF EX-OP = 2
                        *> Reduce SUBSCRIPT: top of VAL-STK is index ID
                        COMPUTE VAL-SP = VAL-SP - 1
                        MOVE VAL-ID(VAL-SP) TO TMP-E
                        IF TK-KIND = 139
                            *> ARR(idx) OF BASED-REC
                            PERFORM ADV-TOK
                            MOVE TK-HASH TO EX-PSYM
                            PERFORM ADV-TOK
                            MOVE EX-PSYM TO FIND-HASH
                            MOVE 3 TO FIND-KIND
                            MOVE 999999 TO FIND-PARENT
                            PERFORM FIND-SYM
                            MOVE FIND-RES TO TMP-F
                            MOVE EX-SYM TO FIND-HASH
                            MOVE 4 TO FIND-KIND
                            MOVE TMP-F TO FIND-PARENT
                            PERFORM FIND-SYM
                            MOVE FIND-RES TO TMP-G
                            *> Save idx in TMP-I
                            MOVE TMP-E TO TMP-I
                            *> Load base ptr
                            COMPUTE TMP-K = TMP-F * 8 + 4
                            MOVE SYM-W(TMP-K) OF SYM-BUF TO LD-PTR
                            COMPUTE TMP-K = TMP-F * 8 + 5
                            MOVE SYM-W(TMP-K) OF SYM-BUF TO LD-TY
                            MOVE 6 TO LD-SC
                            MOVE 8 TO LD-ALN
                            PERFORM EMIT-LOAD
                            MOVE LD-RES TO TMP-H
                            *> Member index const
                            MOVE ID-I32 TO C-TYPE
                            COMPUTE TMP-K = TMP-G * 8 + 6
                            MOVE SYM-W(TMP-K) OF SYM-BUF TO C-VAL
                            PERFORM GET-CONST
                            *> Element type from baseType (+2)
                            COMPUTE TMP-K = TMP-G * 8 + 2
                            MOVE SYM-W(TMP-K) OF SYM-BUF TO TMP-A
                            COMPUTE TMP-K = TMP-G * 8 + 4
                            MOVE SYM-W(TMP-K) OF SYM-BUF TO TMP-B
                            PERFORM GET-SCALAR-TYPE
                            MOVE TMP-C TO LD-TY
                            MOVE 4 TO LD-ALN
                            COMPUTE TMP-K = TMP-G * 8 + 2
                            IF SYM-W(TMP-K) OF SYM-BUF = 4
                                MOVE 8 TO LD-ALN
                            END-IF
                            MOVE LD-TY TO PT-BASE
                            MOVE 5349 TO PT-SC
                            PERFORM GET-PTR-TYPE
                            MOVE NEXT-ID TO LD-PTR
                            COMPUTE NEXT-ID = NEXT-ID + 1
                            MOVE 3 TO CUR-STRM
                            MOVE 65 TO W-OP
                            MOVE PT-RES TO W-A0
                            MOVE LD-PTR TO W-A1
                            MOVE TMP-H TO W-A2
                            MOVE C-RES TO W-A3
                            MOVE TMP-I TO W-A4
                            PERFORM EMIT-OP5
                            MOVE 5349 TO LD-SC
                            PERFORM EMIT-LOAD
                            MOVE LD-RES TO VAL-ID(VAL-SP)
                            MOVE LD-TY TO VAL-TY(VAL-SP)
                            COMPUTE VAL-SP = VAL-SP + 1
                        ELSE
                            *> Private array ARR(idx)
                            MOVE TMP-E TO TMP-I
                            MOVE EX-SYM TO FIND-HASH
                            MOVE 1 TO FIND-KIND
                            MOVE 999999 TO FIND-PARENT
                            PERFORM FIND-SYM
                            MOVE FIND-RES TO TMP-G
                            COMPUTE TMP-K = TMP-G * 8 + 2
                            MOVE SYM-W(TMP-K) OF SYM-BUF TO TMP-A
                            COMPUTE TMP-K = TMP-G * 8 + 3
                            MOVE SYM-W(TMP-K) OF SYM-BUF TO TMP-B
                            PERFORM GET-SCALAR-TYPE
                            MOVE TMP-C TO LD-TY
                            MOVE LD-TY TO PT-BASE
                            MOVE 6 TO PT-SC
                            PERFORM GET-PTR-TYPE
                            MOVE NEXT-ID TO LD-PTR
                            COMPUTE NEXT-ID = NEXT-ID + 1
                            COMPUTE TMP-K = TMP-G * 8 + 4
                            MOVE SYM-W(TMP-K) OF SYM-BUF TO TMP-H
                            MOVE 3 TO CUR-STRM
                            MOVE 65 TO W-OP
                            MOVE PT-RES TO W-A0
                            MOVE LD-PTR TO W-A1
                            MOVE TMP-H TO W-A2
                            MOVE TMP-I TO W-A3
                            PERFORM EMIT-OP4
                            MOVE 6 TO LD-SC
                            MOVE 4 TO LD-ALN
                            PERFORM EMIT-LOAD
                            MOVE LD-RES TO VAL-ID(VAL-SP)
                            MOVE LD-TY TO VAL-TY(VAL-SP)
                            COMPUTE VAL-SP = VAL-SP + 1
                        END-IF
                    ELSE
                        IF EX-OP = 3 OR EX-OP = 4
                            *> INT-TO-UINT (3) or UINT-TO-INT (4) -> OpBitcast (124)
                            COMPUTE VAL-SP = VAL-SP - 1
                            MOVE VAL-ID(VAL-SP) TO EX-L-ID
                            MOVE NEXT-ID TO EX-OUT-ID
                            COMPUTE NEXT-ID = NEXT-ID + 1
                            IF EX-OP = 3
                                MOVE ID-U32 TO EX-OUT-TY
                            ELSE
                                MOVE ID-I32 TO EX-OUT-TY
                            END-IF
                            MOVE 3 TO CUR-STRM
                            MOVE 124 TO W-OP
                            MOVE EX-OUT-TY TO W-A0
                            MOVE EX-OUT-ID TO W-A1
                            MOVE EX-L-ID TO W-A2
                            PERFORM EMIT-OP3
                            MOVE EX-OUT-ID TO VAL-ID(VAL-SP)
                            MOVE EX-OUT-TY TO VAL-TY(VAL-SP)
                            COMPUTE VAL-SP = VAL-SP + 1
                        END-IF
                    END-IF
                END-IF
            ELSE
                *> Map token to binary operator code
                MOVE 0 TO EX-OP
                EVALUATE TK-KIND
                    WHEN 152 MOVE 10 TO EX-OP
                    WHEN 151 MOVE 11 TO EX-OP
                    WHEN 14  MOVE 20 TO EX-OP
                    WHEN 15  MOVE 21 TO EX-OP
                    WHEN 16  MOVE 22 TO EX-OP
                    WHEN 17  MOVE 23 TO EX-OP
                    WHEN 18  MOVE 24 TO EX-OP
                    WHEN 19  MOVE 25 TO EX-OP
                    WHEN 155 MOVE 30 TO EX-OP
                    WHEN 156 MOVE 31 TO EX-OP
                    WHEN 157 MOVE 32 TO EX-OP
                    WHEN 159 MOVE 33 TO EX-OP
                    WHEN 160 MOVE 34 TO EX-OP
                    WHEN 20  MOVE 40 TO EX-OP
                    WHEN 21  MOVE 41 TO EX-OP
                    WHEN 22  MOVE 42 TO EX-OP
                    WHEN 23  MOVE 43 TO EX-OP
                    WHEN 154 MOVE 44 TO EX-OP
                END-EVALUATE
                IF EX-OP = 0
                    MOVE 1 TO EX-DONE
                ELSE
                    MOVE EX-OP TO TMP-A
                    PERFORM GET-OP-PREC
                    MOVE TMP-B TO EX-PREC
                    MOVE 1 TO TMP-F
                    PERFORM UNTIL OP-SP = 0 OR TMP-F = 0
                        MOVE OP-STK(OP-SP - 1) TO TMP-A
                        IF TMP-A <= 4
                            MOVE 0 TO TMP-F
                        ELSE
                            PERFORM GET-OP-PREC
                            IF TMP-B >= EX-PREC
                                PERFORM REDUCE-ONE-OP
                            ELSE
                                MOVE 0 TO TMP-F
                            END-IF
                        END-IF
                    END-PERFORM
                    MOVE EX-OP TO OP-STK(OP-SP)
                    COMPUTE OP-SP = OP-SP + 1
                    PERFORM ADV-TOK
                    MOVE 0 TO EX-WANT-OP
                END-IF
            END-IF
        END-IF
    END-PERFORM.

    PERFORM UNTIL OP-SP = 0
        PERFORM REDUCE-ONE-OP
    END-PERFORM.

    IF VAL-SP > 0
        MOVE VAL-ID(0) TO EX-RES-ID
        MOVE VAL-TY(0) TO EX-RES-TY
    END-IF.

*> Parse an lvalue: VAR, ARR(expr), FIELD OF REC, ARR(expr) OF REC
*> Outputs: LV-PTR-ID, LV-VAL-TY, LV-SC, LV-ALN
EMIT-LVALUE.
    MOVE TK-HASH TO LV-SYM.
    PERFORM ADV-TOK.
    MOVE 0 TO EX-IS-ARR.
    MOVE 0 TO LV-IDX.
    IF TK-KIND = 11
        MOVE 1 TO EX-IS-ARR
        PERFORM ADV-TOK
        MOVE ID-U32 TO EX-EXPECT
        PERFORM EMIT-EXPR
        MOVE EX-RES-ID TO LV-IDX
        IF TK-KIND = 12
            PERFORM ADV-TOK
        END-IF
    END-IF.

    IF TK-KIND = 139
        *> OF <BASED-REC>
        PERFORM ADV-TOK
        MOVE TK-HASH TO EX-PSYM
        PERFORM ADV-TOK
        MOVE EX-PSYM TO FIND-HASH
        MOVE 3 TO FIND-KIND
        MOVE 999999 TO FIND-PARENT
        PERFORM FIND-SYM
        MOVE FIND-RES TO TMP-F
        MOVE LV-SYM TO FIND-HASH
        MOVE 4 TO FIND-KIND
        MOVE TMP-F TO FIND-PARENT
        PERFORM FIND-SYM
        MOVE FIND-RES TO TMP-G
        *> Load base ptr from BASED record
        COMPUTE TMP-K = TMP-F * 8 + 4
        MOVE SYM-W(TMP-K) OF SYM-BUF TO LD-PTR
        COMPUTE TMP-K = TMP-F * 8 + 5
        MOVE SYM-W(TMP-K) OF SYM-BUF TO LD-TY
        MOVE 6 TO LD-SC
        MOVE 8 TO LD-ALN
        PERFORM EMIT-LOAD
        MOVE LD-RES TO TMP-H
        *> Member index const
        MOVE ID-I32 TO C-TYPE
        COMPUTE TMP-K = TMP-G * 8 + 6
        MOVE SYM-W(TMP-K) OF SYM-BUF TO C-VAL
        PERFORM GET-CONST
        *> Element/member type
        COMPUTE TMP-K = TMP-G * 8 + 2
        MOVE SYM-W(TMP-K) OF SYM-BUF TO TMP-A
        COMPUTE TMP-K = TMP-G * 8 + 4
        MOVE SYM-W(TMP-K) OF SYM-BUF TO TMP-B
        PERFORM GET-SCALAR-TYPE
        MOVE TMP-C TO LV-VAL-TY
        MOVE 4 TO LV-ALN
        COMPUTE TMP-K = TMP-G * 8 + 2
        IF SYM-W(TMP-K) OF SYM-BUF = 4
            MOVE 8 TO LV-ALN
        END-IF
        MOVE LV-VAL-TY TO PT-BASE
        MOVE 5349 TO PT-SC
        PERFORM GET-PTR-TYPE
        MOVE NEXT-ID TO LV-PTR-ID
        COMPUTE NEXT-ID = NEXT-ID + 1
        MOVE 5349 TO LV-SC
        MOVE 3 TO CUR-STRM
        IF EX-IS-ARR = 1
            MOVE 65 TO W-OP
            MOVE PT-RES TO W-A0
            MOVE LV-PTR-ID TO W-A1
            MOVE TMP-H TO W-A2
            MOVE C-RES TO W-A3
            MOVE LV-IDX TO W-A4
            PERFORM EMIT-OP5
        ELSE
            MOVE 65 TO W-OP
            MOVE PT-RES TO W-A0
            MOVE LV-PTR-ID TO W-A1
            MOVE TMP-H TO W-A2
            MOVE C-RES TO W-A3
            PERFORM EMIT-OP4
        END-IF
    ELSE
        *> Private variable or array
        MOVE LV-SYM TO FIND-HASH
        MOVE 1 TO FIND-KIND
        MOVE 999999 TO FIND-PARENT
        PERFORM FIND-SYM
        MOVE FIND-RES TO TMP-G
        MOVE 6 TO LV-SC
        MOVE 4 TO LV-ALN
        IF EX-IS-ARR = 1
            COMPUTE TMP-K = TMP-G * 8 + 2
            MOVE SYM-W(TMP-K) OF SYM-BUF TO TMP-A
            COMPUTE TMP-K = TMP-G * 8 + 3
            MOVE SYM-W(TMP-K) OF SYM-BUF TO TMP-B
            PERFORM GET-SCALAR-TYPE
            MOVE TMP-C TO LV-VAL-TY
            MOVE LV-VAL-TY TO PT-BASE
            MOVE 6 TO PT-SC
            PERFORM GET-PTR-TYPE
            MOVE NEXT-ID TO LV-PTR-ID
            COMPUTE NEXT-ID = NEXT-ID + 1
            COMPUTE TMP-K = TMP-G * 8 + 4
            MOVE SYM-W(TMP-K) OF SYM-BUF TO TMP-H
            MOVE 3 TO CUR-STRM
            MOVE 65 TO W-OP
            MOVE PT-RES TO W-A0
            MOVE LV-PTR-ID TO W-A1
            MOVE TMP-H TO W-A2
            MOVE LV-IDX TO W-A3
            PERFORM EMIT-OP4
        ELSE
            COMPUTE TMP-K = TMP-G * 8 + 4
            MOVE SYM-W(TMP-K) OF SYM-BUF TO LV-PTR-ID
            COMPUTE TMP-K = TMP-G * 8 + 5
            MOVE SYM-W(TMP-K) OF SYM-BUF TO LV-VAL-TY
        END-IF
    END-IF.

*> Prescan current EVALUATE's WHEN cases (respecting nested EVALUATEs)
*> Allocates case labels into SW-LBLS[SW-TOP ..], fills SW-VALS/SW-VGRP
PRESCAN-EVALUATE.
    MOVE TOK-POS TO TMP-D.
    MOVE 0 TO TMP-E.
    *> TMP-E = nesting depth, SW-VCNT = value count, SW-GCNT = group count, SW-HAS-OTH = 0/1
    MOVE 0 TO SW-VCNT.
    MOVE 0 TO SW-GCNT.
    MOVE 0 TO SW-HAS-OTH.
    MOVE 0 TO TMP-F.
    *> TMP-F = 1 iff last top-level token was a WHEN value (consecutive WHENs share a group)

    PERFORM UNTIL TK-KIND = 0 OR (TK-KIND = 146 AND TMP-E = 0)
        IF TK-KIND = 143
            COMPUTE TMP-E = TMP-E + 1
            PERFORM ADV-TOK
        ELSE
            IF TK-KIND = 146
                COMPUTE TMP-E = TMP-E - 1
                PERFORM ADV-TOK
            ELSE
                IF TMP-E = 0 AND TK-KIND = 144
                    PERFORM ADV-TOK
                    IF TK-KIND = 145
                        MOVE 1 TO SW-HAS-OTH
                        MOVE 0 TO TMP-F
                        PERFORM ADV-TOK
                    ELSE
                        IF TMP-F = 0
                            COMPUTE TMP-J = SW-TOP + SW-GCNT
                            MOVE NEXT-ID TO SW-LBLS(TMP-J)
                            COMPUTE NEXT-ID = NEXT-ID + 1
                            COMPUTE SW-GCNT = SW-GCNT + 1
                        END-IF
                        IF TK-KIND = 21
                            PERFORM ADV-TOK
                            COMPUTE TMP-H = 0 - TK-VAL
                        ELSE
                            MOVE TK-VAL TO TMP-H
                        END-IF
                        MOVE TMP-H TO SW-VALS(SW-VCNT)
                        COMPUTE TMP-K = SW-GCNT - 1
                        MOVE TMP-K TO SW-VGRP(SW-VCNT)
                        COMPUTE SW-VCNT = SW-VCNT + 1
                        MOVE 1 TO TMP-F
                        PERFORM ADV-TOK
                    END-IF
                ELSE
                    IF TMP-E = 0
                        MOVE 0 TO TMP-F
                    END-IF
                    PERFORM ADV-TOK
                END-IF
            END-IF
        END-IF
    END-PERFORM.

    MOVE TMP-D TO TOK-POS.
    PERFORM PEEK-TOK.

*> Main PROCEDURE DIVISION codegen loop (iterative via CF stack!)
EMIT-PROCEDURE.
    MOVE 0 TO CUR-PARA-IDX.
    MOVE 0 TO CF-SP.
    MOVE 0 TO SW-TOP.
    MOVE 0 TO BLK-TERM.
    MOVE 0 TO PR-OPEN.

    PERFORM UNTIL TK-KIND = 0 OR ERR-CODE <> 0
        IF TK-KIND = 10
            PERFORM ADV-TOK
        ELSE
            *> Paragraph header (only at top level CF-SP = 0)
            IF CF-SP = 0 AND TK-KIND = 1 AND NX-KIND = 10
                IF PR-OPEN = 1
                    IF BLK-TERM = 0
                        MOVE 3 TO CUR-STRM
                        MOVE 253 TO W-OP
                        PERFORM EMIT-OP0
                    END-IF
                    MOVE 3 TO CUR-STRM
                    MOVE 56 TO W-OP
                    PERFORM EMIT-OP0
                END-IF
                *> Lookup paragraph function ID (kind = 5)
                MOVE TK-HASH TO FIND-HASH
                MOVE 5 TO FIND-KIND
                MOVE 999999 TO FIND-PARENT
                PERFORM FIND-SYM
                COMPUTE PR-K = FIND-RES * 8 + 4
                MOVE SYM-W(PR-K) OF SYM-BUF TO PR-A
                MOVE 3 TO CUR-STRM
                MOVE 54 TO W-OP
                MOVE ID-VOID TO W-A0
                MOVE PR-A TO W-A1
                MOVE 0 TO W-A2
                MOVE ID-VFUNC TO W-A3
                PERFORM EMIT-OP4
                MOVE NEXT-ID TO PR-B
                COMPUTE NEXT-ID = NEXT-ID + 1
                MOVE 248 TO W-OP
                MOVE PR-B TO W-A0
                PERFORM EMIT-OP1
                MOVE 1 TO PR-OPEN
                MOVE 0 TO BLK-TERM
                PERFORM ADV-TOK
                PERFORM ADV-TOK
            ELSE
                EVALUATE TK-KIND
                    WHEN 150
                        *> GOBACK
                        PERFORM ADV-TOK
                        IF BLK-TERM = 0
                            MOVE 3 TO CUR-STRM
                            MOVE 253 TO W-OP
                            PERFORM EMIT-OP0
                            MOVE 1 TO BLK-TERM
                        END-IF
                    WHEN 135
                        *> MOVE <expr> TO <lvalue>
                        PERFORM ADV-TOK
                        MOVE ID-U32 TO EX-EXPECT
                        PERFORM EMIT-EXPR
                        MOVE EX-RES-ID TO PR-I
                        MOVE EX-RES-TY TO PR-TY
                        IF TK-KIND = 120
                            PERFORM ADV-TOK
                        END-IF
                        PERFORM EMIT-LVALUE
                        IF PR-TY <> LV-VAL-TY AND (PR-TY = ID-U32 OR PR-TY = ID-I32) AND (LV-VAL-TY = ID-U32 OR LV-VAL-TY = ID-I32)
                            MOVE NEXT-ID TO PR-A
                            COMPUTE NEXT-ID = NEXT-ID + 1
                            MOVE 3 TO CUR-STRM
                            MOVE 124 TO W-OP
                            MOVE LV-VAL-TY TO W-A0
                            MOVE PR-A TO W-A1
                            MOVE PR-I TO W-A2
                            PERFORM EMIT-OP3
                            MOVE PR-A TO PR-I
                        END-IF
                        MOVE LV-PTR-ID TO ST-PTR
                        MOVE PR-I TO ST-VAL
                        MOVE LV-SC TO ST-SC
                        MOVE LV-ALN TO ST-ALN
                        PERFORM EMIT-STORE
                    WHEN 136
                        *> COMPUTE <lvalue> = <expr>
                        PERFORM ADV-TOK
                        PERFORM EMIT-LVALUE
                        MOVE LV-PTR-ID TO PR-F
                        MOVE LV-VAL-TY TO PR-G
                        MOVE LV-SC TO PR-H
                        MOVE LV-ALN TO PR-I
                        IF TK-KIND = 14
                            PERFORM ADV-TOK
                        END-IF
                        MOVE PR-G TO EX-EXPECT
                        PERFORM EMIT-EXPR
                        MOVE EX-RES-ID TO PR-A
                        IF EX-RES-TY <> PR-G AND (EX-RES-TY = ID-U32 OR EX-RES-TY = ID-I32) AND (PR-G = ID-U32 OR PR-G = ID-I32)
                            MOVE NEXT-ID TO PR-B
                            COMPUTE NEXT-ID = NEXT-ID + 1
                            MOVE 3 TO CUR-STRM
                            MOVE 124 TO W-OP
                            MOVE PR-G TO W-A0
                            MOVE PR-B TO W-A1
                            MOVE PR-A TO W-A2
                            PERFORM EMIT-OP3
                            MOVE PR-B TO PR-A
                        END-IF
                        MOVE PR-F TO ST-PTR
                        MOVE PR-A TO ST-VAL
                        MOVE PR-H TO ST-SC
                        MOVE PR-I TO ST-ALN
                        PERFORM EMIT-STORE
                    WHEN 137
                        *> SET ADDRESS OF <rec> TO <expr>
                        PERFORM ADV-TOK
                        IF TK-KIND = 138
                            PERFORM ADV-TOK
                        END-IF
                        IF TK-KIND = 139
                            PERFORM ADV-TOK
                        END-IF
                        MOVE TK-HASH TO FIND-HASH
                        MOVE 3 TO FIND-KIND
                        MOVE 999999 TO FIND-PARENT
                        PERFORM FIND-SYM
                        MOVE FIND-RES TO PR-F
                        PERFORM ADV-TOK
                        IF TK-KIND = 120
                            PERFORM ADV-TOK
                        END-IF
                        COMPUTE PR-K = PR-F * 8 + 5
                        MOVE SYM-W(PR-K) OF SYM-BUF TO EX-EXPECT
                        PERFORM EMIT-EXPR
                        COMPUTE PR-K = PR-F * 8 + 4
                        MOVE SYM-W(PR-K) OF SYM-BUF TO ST-PTR
                        MOVE EX-RES-ID TO ST-VAL
                        MOVE 6 TO ST-SC
                        MOVE 8 TO ST-ALN
                        PERFORM EMIT-STORE
                    WHEN 140
                        *> IF <cond>
                        PERFORM ADV-TOK
                        MOVE ID-U32 TO EX-EXPECT
                        PERFORM EMIT-EXPR
                        MOVE NEXT-ID TO TMP-A
                        COMPUTE NEXT-ID = NEXT-ID + 1
                        MOVE NEXT-ID TO TMP-B
                        COMPUTE NEXT-ID = NEXT-ID + 1
                        MOVE NEXT-ID TO TMP-C
                        COMPUTE NEXT-ID = NEXT-ID + 1
                        *> TMP-A = thenLbl, TMP-B = elseLbl, TMP-C = mergeLbl
                        MOVE 3 TO CUR-STRM
                        MOVE 247 TO W-OP
                        MOVE TMP-C TO W-A0
                        MOVE 0 TO W-A1
                        PERFORM EMIT-OP2
                        MOVE 250 TO W-OP
                        MOVE EX-RES-ID TO W-A0
                        MOVE TMP-A TO W-A1
                        MOVE TMP-B TO W-A2
                        PERFORM EMIT-OP3
                        MOVE 248 TO W-OP
                        MOVE TMP-A TO W-A0
                        PERFORM EMIT-OP1
                        MOVE 0 TO BLK-TERM
                        MOVE 1 TO CF-KIND(CF-SP)
                        MOVE TMP-B TO CF-L1(CF-SP)
                        MOVE TMP-C TO CF-L2(CF-SP)
                        MOVE 0 TO CF-FLAG(CF-SP)
                        COMPUTE CF-SP = CF-SP + 1
                    WHEN 141
                        *> ELSE
                        PERFORM ADV-TOK
                        COMPUTE TMP-J = CF-SP - 1
                        IF BLK-TERM = 0
                            MOVE 3 TO CUR-STRM
                            MOVE 249 TO W-OP
                            MOVE CF-L2(TMP-J) TO W-A0
                            PERFORM EMIT-OP1
                        END-IF
                        MOVE 3 TO CUR-STRM
                        MOVE 248 TO W-OP
                        MOVE CF-L1(TMP-J) TO W-A0
                        PERFORM EMIT-OP1
                        MOVE 0 TO BLK-TERM
                        MOVE 1 TO CF-FLAG(TMP-J)
                    WHEN 142
                        *> END-IF
                        PERFORM ADV-TOK
                        COMPUTE CF-SP = CF-SP - 1
                        IF BLK-TERM = 0
                            MOVE 3 TO CUR-STRM
                            MOVE 249 TO W-OP
                            MOVE CF-L2(CF-SP) TO W-A0
                            PERFORM EMIT-OP1
                        END-IF
                        IF CF-FLAG(CF-SP) = 0
                            *> No ELSE branch: emit empty elseLbl -> mergeLbl
                            MOVE 3 TO CUR-STRM
                            MOVE 248 TO W-OP
                            MOVE CF-L1(CF-SP) TO W-A0
                            PERFORM EMIT-OP1
                            MOVE 249 TO W-OP
                            MOVE CF-L2(CF-SP) TO W-A0
                            PERFORM EMIT-OP1
                        END-IF
                        MOVE 3 TO CUR-STRM
                        MOVE 248 TO W-OP
                        MOVE CF-L2(CF-SP) TO W-A0
                        PERFORM EMIT-OP1
                        MOVE 0 TO BLK-TERM
                    WHEN 143
                        *> EVALUATE <expr>
                        PERFORM ADV-TOK
                        MOVE ID-U32 TO EX-EXPECT
                        PERFORM EMIT-EXPR
                        MOVE EX-RES-ID TO TMP-I
                        PERFORM PRESCAN-EVALUATE
                        MOVE NEXT-ID TO TMP-C
                        COMPUTE NEXT-ID = NEXT-ID + 1
                        *> TMP-C = mergeLbl, TMP-B = defaultLbl
                        IF SW-HAS-OTH = 1
                            MOVE NEXT-ID TO TMP-B
                            COMPUTE NEXT-ID = NEXT-ID + 1
                        ELSE
                            MOVE TMP-C TO TMP-B
                        END-IF
                        MOVE 3 TO CUR-STRM
                        MOVE 247 TO W-OP
                        MOVE TMP-C TO W-A0
                        MOVE 0 TO W-A1
                        PERFORM EMIT-OP2
                        *> Emit OpSwitch (251): 3 + 2 * SW-VCNT words
                        COMPUTE W-WORD = ((3 + SW-VCNT * 2) BIT-LSHIFT 16) BIT-OR 251
                        PERFORM EMIT-WORD
                        MOVE TMP-I TO W-WORD
                        PERFORM EMIT-WORD
                        MOVE TMP-B TO W-WORD
                        PERFORM EMIT-WORD
                        MOVE 0 TO TMP-J
                        PERFORM UNTIL TMP-J >= SW-VCNT
                            MOVE SW-VALS(TMP-J) TO W-WORD
                            PERFORM EMIT-WORD
                            COMPUTE TMP-K = SW-TOP + SW-VGRP(TMP-J)
                            MOVE SW-LBLS(TMP-K) TO W-WORD
                            PERFORM EMIT-WORD
                            COMPUTE TMP-J = TMP-J + 1
                        END-PERFORM
                        MOVE 1 TO BLK-TERM
                        MOVE 2 TO CF-KIND(CF-SP)
                        MOVE TMP-B TO CF-L1(CF-SP)
                        MOVE TMP-C TO CF-L2(CF-SP)
                        MOVE SW-GCNT TO CF-L3(CF-SP)
                        MOVE SW-HAS-OTH TO CF-FLAG(CF-SP)
                        MOVE SW-TOP TO CF-BASE(CF-SP)
                        MOVE 0 TO CF-CUR(CF-SP)
                        COMPUTE SW-TOP = SW-TOP + SW-GCNT
                        COMPUTE CF-SP = CF-SP + 1
                    WHEN 144
                        *> WHEN <int> ... or WHEN OTHER
                        PERFORM ADV-TOK
                        COMPUTE TMP-J = CF-SP - 1
                        IF BLK-TERM = 0
                            MOVE 3 TO CUR-STRM
                            MOVE 249 TO W-OP
                            MOVE CF-L2(TMP-J) TO W-A0
                            PERFORM EMIT-OP1
                        END-IF
                        IF TK-KIND = 145
                            PERFORM ADV-TOK
                            MOVE 3 TO CUR-STRM
                            MOVE 248 TO W-OP
                            MOVE CF-L1(TMP-J) TO W-A0
                            PERFORM EMIT-OP1
                            MOVE 0 TO BLK-TERM
                        ELSE
                            *> Consume consecutive WHEN <int> labels in this group
                            IF TK-KIND = 21
                                PERFORM ADV-TOK
                            END-IF
                            PERFORM ADV-TOK
                            PERFORM UNTIL TK-KIND <> 144 OR NX-KIND = 145
                                PERFORM ADV-TOK
                                IF TK-KIND = 21
                                    PERFORM ADV-TOK
                                END-IF
                                PERFORM ADV-TOK
                            END-PERFORM
                            COMPUTE TMP-K = CF-BASE(TMP-J) + CF-CUR(TMP-J)
                            MOVE 3 TO CUR-STRM
                            MOVE 248 TO W-OP
                            MOVE SW-LBLS(TMP-K) TO W-A0
                            PERFORM EMIT-OP1
                            COMPUTE CF-CUR(TMP-J) = CF-CUR(TMP-J) + 1
                            MOVE 0 TO BLK-TERM
                        END-IF
                    WHEN 146
                        *> END-EVALUATE
                        PERFORM ADV-TOK
                        COMPUTE CF-SP = CF-SP - 1
                        IF BLK-TERM = 0
                            MOVE 3 TO CUR-STRM
                            MOVE 249 TO W-OP
                            MOVE CF-L2(CF-SP) TO W-A0
                            PERFORM EMIT-OP1
                        END-IF
                        MOVE CF-BASE(CF-SP) TO SW-TOP
                        MOVE 3 TO CUR-STRM
                        MOVE 248 TO W-OP
                        MOVE CF-L2(CF-SP) TO W-A0
                        PERFORM EMIT-OP1
                        MOVE 0 TO BLK-TERM
                    WHEN 147
                        *> PERFORM <para> or PERFORM UNTIL <cond>
                        PERFORM ADV-TOK
                        IF TK-KIND = 148
                            PERFORM ADV-TOK
                            MOVE NEXT-ID TO TMP-A
                            COMPUTE NEXT-ID = NEXT-ID + 1
                            MOVE NEXT-ID TO TMP-B
                            COMPUTE NEXT-ID = NEXT-ID + 1
                            MOVE NEXT-ID TO TMP-C
                            COMPUTE NEXT-ID = NEXT-ID + 1
                            MOVE NEXT-ID TO TMP-D
                            COMPUTE NEXT-ID = NEXT-ID + 1
                            *> TMP-A=hdr, TMP-B=body, TMP-C=cont, TMP-D=merge
                            MOVE 3 TO CUR-STRM
                            MOVE 249 TO W-OP
                            MOVE TMP-A TO W-A0
                            PERFORM EMIT-OP1
                            MOVE 248 TO W-OP
                            MOVE TMP-A TO W-A0
                            PERFORM EMIT-OP1
                            MOVE 3 TO CF-KIND(CF-SP)
                            MOVE TMP-A TO CF-L1(CF-SP)
                            MOVE TMP-D TO CF-L2(CF-SP)
                            MOVE TMP-C TO CF-L3(CF-SP)
                            MOVE TMP-B TO CF-FLAG(CF-SP)
                            COMPUTE CF-SP = CF-SP + 1
                            MOVE ID-U32 TO EX-EXPECT
                            PERFORM EMIT-EXPR
                            COMPUTE TMP-J = CF-SP - 1
                            MOVE 3 TO CUR-STRM
                            MOVE 246 TO W-OP
                            MOVE CF-L2(TMP-J) TO W-A0
                            MOVE CF-L3(TMP-J) TO W-A1
                            MOVE 0 TO W-A2
                            PERFORM EMIT-OP3
                            MOVE 250 TO W-OP
                            MOVE EX-RES-ID TO W-A0
                            MOVE CF-L2(TMP-J) TO W-A1
                            MOVE CF-FLAG(TMP-J) TO W-A2
                            PERFORM EMIT-OP3
                            MOVE 248 TO W-OP
                            MOVE CF-FLAG(TMP-J) TO W-A0
                            PERFORM EMIT-OP1
                            MOVE 0 TO BLK-TERM
                        ELSE
                            *> Out-of-line PERFORM <para>
                            MOVE TK-HASH TO FIND-HASH
                            MOVE 5 TO FIND-KIND
                            MOVE 999999 TO FIND-PARENT
                            PERFORM FIND-SYM
                            IF FIND-RES = 999999
                                MOVE 4 TO ERR-CODE
                                MOVE TK-LINE TO ERR-LINE
                                MOVE TK-HASH TO ERR-TOK
                            ELSE
                                COMPUTE TMP-K = FIND-RES * 8 + 4
                                MOVE SYM-W(TMP-K) OF SYM-BUF TO TMP-A
                                MOVE NEXT-ID TO TMP-B
                                COMPUTE NEXT-ID = NEXT-ID + 1
                                MOVE 3 TO CUR-STRM
                                MOVE 57 TO W-OP
                                MOVE ID-VOID TO W-A0
                                MOVE TMP-B TO W-A1
                                MOVE TMP-A TO W-A2
                                PERFORM EMIT-OP3
                            END-IF
                            PERFORM ADV-TOK
                        END-IF
                    WHEN 149
                        *> END-PERFORM
                        PERFORM ADV-TOK
                        COMPUTE CF-SP = CF-SP - 1
                        IF BLK-TERM = 0
                            MOVE 3 TO CUR-STRM
                            MOVE 249 TO W-OP
                            MOVE CF-L3(CF-SP) TO W-A0
                            PERFORM EMIT-OP1
                        END-IF
                        MOVE 3 TO CUR-STRM
                        MOVE 248 TO W-OP
                        MOVE CF-L3(CF-SP) TO W-A0
                        PERFORM EMIT-OP1
                        MOVE 249 TO W-OP
                        MOVE CF-L1(CF-SP) TO W-A0
                        PERFORM EMIT-OP1
                        MOVE 248 TO W-OP
                        MOVE CF-L2(CF-SP) TO W-A0
                        PERFORM EMIT-OP1
                        MOVE 0 TO BLK-TERM
                    WHEN OTHER
                        MOVE 5 TO ERR-CODE
                        MOVE TK-LINE TO ERR-LINE
                        MOVE TK-KIND TO ERR-TOK
                END-EVALUATE
            END-IF
        END-IF
    END-PERFORM.

    *> Close final paragraph function
    IF PR-OPEN = 1
        IF BLK-TERM = 0
            MOVE 3 TO CUR-STRM
            MOVE 253 TO W-OP
            PERFORM EMIT-OP0
        END-IF
        MOVE 3 TO CUR-STRM
        MOVE 56 TO W-OP
        PERFORM EMIT-OP0
    END-IF.

*> ============================================================================
*> PASS 4: STITCH SPIR-V HEADER + STREAMS INTO OUT-BUF
*> ============================================================================
STITCH-OUTPUT.
    MOVE 0 TO TMP-A.
    *> 5-word SPIR-V 1.3 header
    MOVE 119734787 TO OUT-W(0) OF OUT-BUF.
    MOVE 66304 TO OUT-W(1) OF OUT-BUF.
    MOVE 0 TO OUT-W(2) OF OUT-BUF.
    MOVE NEXT-ID TO OUT-W(3) OF OUT-BUF.
    MOVE 0 TO OUT-W(4) OF OUT-BUF.
    MOVE 5 TO TMP-A.

    *> Copy capStream (base 0)
    MOVE 0 TO TMP-I.
    PERFORM UNTIL TMP-I >= CAP-LEN
        MOVE SCR-W(TMP-I) OF SCRATCH-BUF TO OUT-W(TMP-A) OF OUT-BUF
        COMPUTE TMP-A = TMP-A + 1
        COMPUTE TMP-I = TMP-I + 1
    END-PERFORM.

    *> Copy annoStream (base 65536)
    MOVE 0 TO TMP-I.
    PERFORM UNTIL TMP-I >= ANNO-LEN
        COMPUTE TMP-K = 65536 + TMP-I
        MOVE SCR-W(TMP-K) OF SCRATCH-BUF TO OUT-W(TMP-A) OF OUT-BUF
        COMPUTE TMP-A = TMP-A + 1
        COMPUTE TMP-I = TMP-I + 1
    END-PERFORM.

    *> Copy typeStream (base 131072)
    MOVE 0 TO TMP-I.
    PERFORM UNTIL TMP-I >= TYPE-LEN
        COMPUTE TMP-K = 131072 + TMP-I
        MOVE SCR-W(TMP-K) OF SCRATCH-BUF TO OUT-W(TMP-A) OF OUT-BUF
        COMPUTE TMP-A = TMP-A + 1
        COMPUTE TMP-I = TMP-I + 1
    END-PERFORM.

    *> Copy bodyStream (base 196608)
    MOVE 0 TO TMP-I.
    PERFORM UNTIL TMP-I >= BODY-LEN
        COMPUTE TMP-K = 196608 + TMP-I
        MOVE SCR-W(TMP-K) OF SCRATCH-BUF TO OUT-W(TMP-A) OF OUT-BUF
        COMPUTE TMP-A = TMP-A + 1
        COMPUTE TMP-I = TMP-I + 1
    END-PERFORM.

    MOVE TMP-A TO ST-OUT-WORDS OF STATUS-REC.
