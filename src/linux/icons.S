/* The icon sheet, inside the .so (a resource in the Windows build). */
    .section .rodata
    .globl veIconSheet, veIconSheetEnd
    .hidden veIconSheet
    .hidden veIconSheetEnd
veIconSheet:
    .incbin "assets/editor_icons.png"
veIconSheetEnd:
    .byte 0
    .section .note.GNU-stack,"",@progbits
