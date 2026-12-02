; Leaf functions, Microsoft x64 ABI. Physical-address operands are passed by pointer.
.code
SyleVmxOn PROC
    vmxon qword ptr [rcx]
    setna al
    movzx eax, al
    ret
SyleVmxOn ENDP
SyleVmxClear PROC
    vmclear qword ptr [rcx]
    setna al
    movzx eax, al
    ret
SyleVmxClear ENDP
SyleVmxLoad PROC
    vmptrld qword ptr [rcx]
    setna al
    movzx eax, al
    ret
SyleVmxLoad ENDP
SyleVmxCurrent PROC
    vmptrst qword ptr [rcx]
    setna al
    movzx eax, al
    ret
SyleVmxCurrent ENDP
SyleVmxOff PROC
    vmxoff
    setna al
    movzx eax, al
    ret
SyleVmxOff ENDP
END
