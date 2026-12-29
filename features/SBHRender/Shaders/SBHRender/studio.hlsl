struct Quad { float4 clip:SV_Position;float2 uv:TEXCOORD0; };
Quad ScreenVS(uint i:SV_VertexID) {
    Quad o;o.uv=float2((i<<1)&2,i&2);o.clip=float4(o.uv*float2(2,-2)+float2(-1,1),0,1);return o;
}
