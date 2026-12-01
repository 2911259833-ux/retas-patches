using System;
using System.Collections.Generic;
using System.IO;
using System.Security.Cryptography;

namespace Retas.DevKit {
    public static class ImageIdentity {
        public const int BlockSize=65536;
        public static string[] BlockHashes(byte[] image) {
            var blocks=new List<string>();
            using(var sha=SHA256.Create()){
                for(int at=0;at<image.Length;at+=BlockSize)
                    blocks.Add(BitConverter.ToString(sha.ComputeHash(image,at,Math.Min(BlockSize,image.Length-at))).Replace("-","").ToLowerInvariant());
            }
            return blocks.ToArray();
        }

        static int Header(byte[] bytes){
            if(bytes==null || bytes.Length<64 || BitConverter.ToUInt16(bytes,0)!=0x5a4d)return -1;
            int pe=BitConverter.ToInt32(bytes,60);
            return pe>=64 && pe<=bytes.Length-92 && BitConverter.ToUInt32(bytes,pe)==0x4550 &&
                BitConverter.ToUInt16(bytes,pe+4)==0x14c && BitConverter.ToUInt16(bytes,pe+24)==0x10b ? pe : -1;
        }
        public static uint StoredChecksum(byte[] image){
            int pe=Header(image);
            if(pe<0)throw new InvalidDataException("Invalid PE32 header");
            return BitConverter.ToUInt32(image,pe+88);
        }
        static uint Checksum(byte[] bytes,int pe){
            uint sum=0;
            for(int i=0;i<bytes.Length;i+=2){
                if(i>=pe+88 && i<pe+92)continue;
                sum+=bytes[i];
                if(i+1<bytes.Length)sum+=(uint)bytes[i+1]<<8;
                sum=(sum&65535)+(sum>>16);
            }
            return (sum&65535)+(sum>>16)+(uint)bytes.Length;
        }
        public static void SetAddressMode(byte[] bytes,bool large,bool checksum){
            int pe=Header(bytes);
            if(pe<0)throw new InvalidDataException("Invalid PE32 header");
            bytes[pe+22]=(byte)((bytes[pe+22]&~32)|(large?32:0));
            BitConverter.GetBytes(checksum?Checksum(bytes,pe):0u).CopyTo(bytes,pe+88);
        }

        // Only accept if a complete candidate image hashes to the recorded digest.
        public static bool RecognizeAddressMode(byte[] bytes,string expected,Func<byte[],string> hash,out bool large,out bool checksum,uint? previousChecksum=null){
            large=checksum=false;
            int pe=Header(bytes);
            if(pe<0)return false;
            large=(bytes[pe+22]&32)!=0;
            uint actual=BitConverter.ToUInt32(bytes,pe+88);
            checksum=actual!=0;
            if(checksum && actual!=previousChecksum && actual!=Checksum(bytes,pe))return false;
            var candidate=(byte[])bytes.Clone();
            foreach(bool mode in new[]{large,!large}){
                foreach(bool sum in new[]{false,true}){
                    SetAddressMode(candidate,mode,sum);
                    if(hash(candidate)==expected)return true;
                }
                // Some linkers preserve a stale checksum. Restore the recorded
                // bytes only for the digest comparison, never as a trust signal.
                BitConverter.GetBytes(previousChecksum??actual).CopyTo(candidate,pe+88);
                if(hash(candidate)==expected)return true;
            }
            return false;
        }
    }
}
