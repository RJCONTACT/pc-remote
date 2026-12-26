from PIL import Image, ImageDraw
S=1024
i=Image.new('RGBA',(S,S)); d=ImageDraw.Draw(i)
d.rounded_rectangle((32,32,992,992),220,fill='#12305f')
d.ellipse((232,232,792,792),outline='#eaf3ff',width=52); d.ellipse((412,412,612,612),fill='#62adff')
i.resize((192,192),Image.LANCZOS).save('phone/res/mipmap-xxhdpi/icon.png')
i.resize((256,256),Image.LANCZOS).save('pc/icon.ico',sizes=[(16,16),(24,24),(32,32),(48,48),(256,256)])
# Apple's icon grid: the shape is 824 of 1024, with room around it
m=Image.new('RGBA',(S,S)); m.alpha_composite(i.crop((32,32,992,992)).resize((824,824),Image.LANCZOS),(100,100)); m.save('mac/icon.png')
