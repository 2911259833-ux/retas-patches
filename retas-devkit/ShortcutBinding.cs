using System;
using System.IO;
using System.Text;
using System.Collections.Generic;
using System.Linq;
internal static class ShortcutBinding {
    static void Require(bool ok,string message) { if(!ok)throw new InvalidDataException(message); }
    internal static byte[] RemoveManager(byte[] bytes,char key) {
        Require(bytes.Length>=26 && BitConverter.ToInt32(bytes,0)==0x43524143 &&
            Encoding.ASCII.GetString(bytes,10,4)=="SLTS","无效的快捷键配置。");
        int end=checked(18+BitConverter.ToInt32(bytes,14)),rows=BitConverter.ToInt32(bytes,18);
        Require(rows>=0 && rows<65536 && end>=22 && end<=bytes.Length-4,"无效的快捷键命令区。");
        for(int p=22,i=0;i<rows;i++){
            Require(p<=end-10,"快捷键记录截断。");
            int length=checked(4+BitConverter.ToInt32(bytes,p)),nameSize=BitConverter.ToUInt16(bytes,p+4);
            int k=checked(p+6+nameSize);
            if(k+4>p+length || length<10 || length>end-p)throw new InvalidDataException("无效的快捷键记录。");
            if(Encoding.ASCII.GetString(bytes,p+6,nameSize)=="EDIT_PLUGIN_MANAGER" &&
                BitConverter.ToUInt16(bytes,k)==key && BitConverter.ToUInt16(bytes,k+2)==3){
                var result=new byte[bytes.Length-length];
                Buffer.BlockCopy(bytes,0,result,0,p);
                Buffer.BlockCopy(bytes,p+length,result,p,bytes.Length-p-length);
                BitConverter.GetBytes(end-18-length).CopyTo(result,14);
                BitConverter.GetBytes(rows-1).CopyTo(result,18);
                return result;
            }
            p+=length;
        }
        return bytes;
    }
    internal static void Validate(byte[] b){
        Require(b!=null && b.Length>=26 && b.Length<=4*1024*1024 && BitConverter.ToInt32(b,0)==0x43524143 &&
            BitConverter.ToUInt16(b,4)==0x100 && BitConverter.ToInt32(b,6)==4 &&
            Encoding.ASCII.GetString(b,10,4)=="SLTS","快捷键文件格式错误。");
        int start=14;
        for(int section=0;section<2;section++){
            Require(start<=b.Length-8,"快捷键区截断。");
            int end=checked(start+4+BitConverter.ToInt32(b,start)),rows=BitConverter.ToInt32(b,start+4),pos=start+8;
            Require(end>=pos && end<=b.Length && rows>=0 && rows<65536,"快捷键区无效。");
            for(int i=0;i<rows;i++){
                Require(pos<=end-4,"快捷键记录截断。");
                int size=BitConverter.ToInt32(b,pos);
                Require(size>=(section==0?6:5) && size<=end-pos-4,"快捷键记录长度无效。");
                if(section==0)Require(BitConverter.ToUInt16(b,pos+4)<=size-6,"快捷键命令名越界。");
                pos+=size+4;
            }
            Require(pos==end,"快捷键数量与长度不符。");start=end;
        }
    }
    internal static byte[] Bind(byte[] b,out char key,string command,int modifiers,string candidates) {
        Func<int,int> i32=offset=>BitConverter.ToInt32(b,offset);
        Func<int,int> u16=offset=>BitConverter.ToUInt16(b,offset);
        Require(b.Length>=26 && i32(0)==0x43524143 && u16(4)==0x100 && i32(6)==4 &&
                Encoding.ASCII.GetString(b,10,4)=="SLTS","请选择 Stylos 的快捷键配置 shortcut.rac。");
        int end=checked(18+i32(14)), rows=i32(18), p=22;
        Require(end>=p && end<=b.Length-4 && rows>=0 && rows<65536,"快捷键配置的命令区无效。");

        var occupied=new HashSet<char>();
        for(int i=0;i<rows;++i) {
            Require(end-p>=10,"快捷键配置中的命令记录不完整。");
            int next=checked(p+4+i32(p)), len=u16(p+4), k=checked(p+6+len);
            Require(k+4<=next && next<=end,"快捷键配置中的命令记录无效。");
            string name=Encoding.ASCII.GetString(b,p+6,len);
            if(name==command) {key=(char)u16(k);return b;}
            if((u16(k+2)&7)==modifiers) {
                char letter=Char.ToUpperInvariant((char)u16(k));
                occupied.Add(letter);
            }
            p=next;
        }
        int toolsEnd=checked(end+4+i32(end));
        Require(toolsEnd>=end+8 && toolsEnd<=b.Length,"快捷键配置的工具区无效。");
        int toolRows=i32(end+4), toolPos=end+8;
        Require(toolRows>=0 && toolRows<=(toolsEnd-toolPos)/9,"快捷键配置的工具数量无效。");
        for(int i=0;i<toolRows;++i) {
            Require(toolsEnd-toolPos>=9,"快捷键配置中的工具记录不完整。");
            int length=i32(toolPos);
            Require(length>=5 && length<=toolsEnd-toolPos-4,"快捷键配置中的工具记录无效。");
            if(modifiers==0)occupied.Add(Char.ToUpperInvariant((char)b[toolPos+8]));
            toolPos+=4+length;
        }
        key=candidates.FirstOrDefault(c=>!occupied.Contains(c));
        Require(key!=0,"候选快捷键均已被占用，请在 Stylos 快捷键设置中释放一个候选组合。");

        byte[] nameBytes=Encoding.ASCII.GetBytes(command);
        using(var stream=new MemoryStream()) using(var w=new BinaryWriter(stream)) {
            w.Write(b,0,14); w.Write(checked(end-18+10+nameBytes.Length)); w.Write(rows+1);
            w.Write(b,22,p-22); w.Write(6+nameBytes.Length); w.Write((ushort)nameBytes.Length);
            w.Write(nameBytes); w.Write((ushort)key); w.Write((ushort)modifiers); w.Write(b,p,b.Length-p);
            return stream.ToArray();
        }
    }
}
