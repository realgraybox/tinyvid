#!/usr/bin/env python3
# Copyright (C) 2026 M. Glargaard, aka graybox
#
# This software is provided "as-is", without any express or implied
# warranty. In no event will the authors be held liable for any damages
# arising from the use of this software.
#
# Permission is granted to anyone to use this software for any purpose,
# including commercial applications, and to alter it and redistribute it
# freely, subject to the following restrictions:
#
# 1. The origin of this software must not be misrepresented; you must not
#    claim that you wrote the original software. If you use this software
#    in a product, an acknowledgment in the product documentation would
#    be appreciated but is not required.
#
# 2. Altered source versions must be plainly marked as such, and must not
#    be misrepresented as being the original software.
#
# 3. This notice may not be removed or altered from any source distribution.
#
# Summarise a TRACE log from aviplay-sim: per segment (between jumps) the
# offset between the picture shown and the sound heard at that moment.
import re,sys,statistics as s
seg=[[]];seeks=[]
for l in open(sys.argv[1]):
    m=re.match(r'TRACE pts=(\S+) clock=(\S+) heard=(\S+)',l)
    if m: p,c,h=map(float,m.groups()); seg[-1].append((p,(p-h)*1000))
    elif 'seek' in l: seeks.append(l.strip()); seg.append([])
for x in seeks: print(x)
for i,g in enumerate(seg):
    if len(g)<5: print("seg",i,"frames",len(g), [round(a,3) for a,_ in g[:3]]); continue
    o=[b for _,b in g[3:]]
    print("seg %d: %d frames pts %.3f..%.3f  A/V ms mean %.1f sd %.1f max|%.1f|"%(i,len(g),g[0][0],g[-1][0],s.mean(o),s.pstdev(o),max(map(abs,o))))
