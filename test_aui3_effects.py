"""对实际 Direct2D 特效输出做像素检查，可传入独立构建的 DLL。"""
from ctypes import CDLL, POINTER, c_int, c_int32, c_uint32
from pathlib import Path
import sys


def main():
    lib = CDLL(str(Path(sys.argv[1] if len(sys.argv)>1 else 'atl_aui3_backends.dll').absolute()))
    run = lib.a3b_effects
    run.argtypes = [c_int,c_int,c_int,POINTER(c_uint32),POINTER(c_int32),c_int]
    run.restype = c_int
    for mode in (1,2):
        if run(mode,0,0,None,None,0) != mode:
            if mode == 1:
                print('硬件设备不可用，跳过硬件专项')
                continue
            raise RuntimeError('WARP 设备创建失败')

        def draw(*ops, color=0xffe04010, side=32, invalid=False):
            src = [color if side//4<=x<3*side//4 and side//4<=y<3*side//4 else 0
                   for y in range(side) for x in range(side)]
            image = (c_uint32*len(src))(*src)
            nodes = (c_int32*(7*len(ops)))(*(j for op in ops for j in (*op,*([0]*(7-len(op))))))
            rc = run(mode,side,side,image,nodes,len(ops))
            if invalid:
                assert rc==-1 and list(image)==src, (ops,rc)
            else:
                assert rc==mode, (ops,rc)
            return lambda x=16,y=16: image[y*side+x]

        try:
            assert draw((1,0,0,3))(6,16)>>24 in range(1,128)
            streak=draw((2,0,0,3,0))
            assert streak(6,16)>0 and streak(16,6)==0
            gray=draw((3,0,0,0))()
            assert (gray&255)==((gray>>8)&255)==((gray>>16)&255)
            assert draw((4,0,0,120))()!=0xffe04010
            assert draw((5,0,0,20))()&255>16
            assert draw((6,0,0,50))()&255<16
            assert draw((7,0,0,100))()==0xff1fbfef
            assert draw((8,0,0,50))()>>24 in (127,128)
            assert draw((9,0,0,100))()!=0xffe04010
            assert draw((10,0,0,0xff00,100))()==0xff00ff00
            assert draw((11,0,0,100))(8,16)!=0xffe04010
            assert draw((12,0,0,100))()&0xffffff==0
            emboss=draw((13,0,0,100))
            assert abs((emboss()&255)-128)<=2 and emboss(8,16)!=emboss()
            assert draw((14,0,0,5,5))(7,16)!=0
            assert draw((15,0,0,5,5))(8,16)==0
            assert draw((16,0,0,3,0x0000ff,100))(6,16)&255>0
            assert draw((17,0,0,4,3))(25,6)!=0
            assert draw((7,0,0,100),(18,0,1,0))()&255<16
            assert draw((17,0,0,8,0),(19,0,1,0))(29,16)==0xffe04010
            assert draw((7,0,0,100),(20,0,1,50))()&255 in (127,128)
            assert draw((7,0,0,100),(7,1,0,100),side=64)(32,32)==0xffe04010
            draw((7,1,0,100),invalid=True)
            draw((1,0,0,-1),invalid=True)
            print(('硬件','WARP')[mode-1],'20 类节点、重建和非法图检查通过')
        finally:
            run(-1,0,0,None,None,0)


if __name__ == '__main__':
    main()
