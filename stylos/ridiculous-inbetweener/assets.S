.section .rdata,"dr"
.globl _blip_png, _blip_png_end, _boom_png, _boom_png_end, _newline_png, _newline_png_end
_blip_png:
.incbin "stylos/ridiculous-inbetweener/assets/blip.png"
_blip_png_end:
_boom_png:
.incbin "stylos/ridiculous-inbetweener/assets/boom.png"
_boom_png_end:
_newline_png:
.incbin "stylos/ridiculous-inbetweener/assets/newline.png"
_newline_png_end:
.globl _gravity_font, _gravity_font_end
_gravity_font:
.incbin "stylos/ridiculous-inbetweener/assets/GravityBold8.ttf"
_gravity_font_end:
