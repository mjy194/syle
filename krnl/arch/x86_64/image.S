.section .rodata
.global mgmt_image_start, mgmt_image_end
mgmt_image_start:
.incbin MGMT_IMAGE_BIN
mgmt_image_end:
.section .note.GNU-stack,"",@progbits
