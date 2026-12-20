*> A scalar operand of a vector arithmetic operation is broadcast exactly once,
*> whichever side it is on and however it is computed.
IDENTIFICATION DIVISION.
PROGRAM-ID. SCALAR-VECTOR-BROADCAST-TEST.
DATA DIVISION.
WORKING-STORAGE SECTION.
    01 A PIC V(3) VALUE (1.0, 2.0, 3.0).
    01 B PIC V(3) VALUE (4.0, 5.0, 6.0).
    01 T PIC FLOAT VALUE 0.25.
    01 N PIC I VALUE 3.
    01 IA PIC IV(2) VALUE (1, 2).
    01 RESULT PIC V(3).
    01 IRESULT PIC IV(2).
PROCEDURE DIVISION.
    MAIN-LOGIC.
        COMPUTE RESULT = 0.5 * (A + B).
        COMPUTE RESULT = (1.0 - T) * A + T * B.
        COMPUTE RESULT = A / (T + 1.0).
        COMPUTE RESULT = A - B / 2.0.
        COMPUTE IRESULT = (N + 1) * IA.
        GOBACK.
