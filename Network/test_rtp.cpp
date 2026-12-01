#ifdef NDEBUG
#undef NDEBUG
#endif
#include "RtpL16.hpp"
#include <array>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
using namespace mixspan::network;

static constexpr std::uint32_t ssrc = 0x11223344;
static std::array<std::uint8_t,kMaxPacketBytes> packet(
    std::uint16_t seq, float left, float right, std::size_t &size) {
  std::array<std::uint8_t,kMaxPacketBytes> bytes{};
  std::array<float,16> samples{};
  for(std::size_t i=0;i<8;++i){
    samples[i*2]=left;
    samples[i*2+1]=right;
  }
  size=encodeL16(bytes.data(),bytes.size(),samples.data(),
                 8,2,seq,seq*8,ssrc);
  assert(size==12+8*2*2);
  return bytes;
}
static bool approx(float a,float b){
  return std::fabs(a-b)<0.00005f;
}

int main() {
  std::array<std::uint8_t,kMaxPacketBytes> encoded{};
  std::array<float,8> original{0.0f,0.5f,-1.0f,1.0f,
                               0.125f,-0.125f,0.9f,-0.9f};
  const auto size=encodeL16(encoded.data(),encoded.size(),original.data(),
                             4,2,65534,8000,ssrc);
  assert(size==28);
  assert(encoded[0]==0x80);
  assert((encoded[1]&0x7f)==96);
  const auto view=decodeHeader(encoded.data(),size,2);
  assert(view);
  assert(view->sequence==65534&&view->timestamp==8000&&view->ssrc==ssrc);
  assert(view->frames==4);
  std::array<float,8> decoded{};
  assert(decodeL16(*view,decoded.data(),decoded.size(),2));
  for(std::size_t i=0;i<original.size();++i)
    assert(approx(original[i],decoded[i]));

  assert(encodeL16(encoded.data(),10,original.data(),4,2,1,0,ssrc)==0);
  assert(encodeL16(encoded.data(),encoded.size(),original.data(),4,0,1,0,ssrc)==0);
  assert(encodeL16(encoded.data(),encoded.size(),original.data(),400,2,1,0,ssrc)==0);
  auto broken=encoded;
  broken[0]=0x40;
  assert(!decodeHeader(broken.data(),size,2));
  broken=encoded;
  broken[1]=95;
  assert(!decodeHeader(broken.data(),size,2));
  assert(!decodeHeader(encoded.data(),size-1,2));

  // Public views can be constructed independently of decodeHeader.
  // Reject invalid views before touching output or dereferencing payload.
  auto invalid = *view;
  invalid.payload = nullptr;
  decoded.fill(0.25f);
  assert(!decodeL16(invalid, decoded.data(), decoded.size(), 2));
  invalid = *view;
  invalid.frames = 0;
  invalid.payloadBytes = 0;
  assert(!decodeL16(invalid, decoded.data(), decoded.size(), 2));
  invalid = *view;
  invalid.frames = kMaxPacketBytes;
  invalid.payloadBytes = kMaxPacketBytes * 4;
  assert(!decodeL16(invalid, decoded.data(), invalid.frames * 2, 2));
  for (auto sample : decoded) assert(sample == 0.25f);

  for (std::size_t n = 0; n <= kHeaderBytes; ++n)
    assert(!decodeHeader(encoded.data(), n, 2));
  for (auto flag : {0x10, 0x20, 0x30}) {
    broken = encoded;
    broken[0] |= flag;
    assert(!decodeHeader(broken.data(), size, 2));
  }
  broken = encoded;
  broken[0] |= 0x0f;
  assert(!decodeHeader(broken.data(), size, 2));
  assert(!decodeHeader(encoded.data(), size, 0));
  assert(!decodeHeader(encoded.data(), size, 9));

  // Rounding just below positive full scale must not wrap to -32768.
  std::array<float, 4> edge{std::nextafter(1.0f, 0.0f), 0.99999f,
                            -1.0f, 1.0f};
  std::array<float, 4> edgeDecoded{};
  const auto edgeSize = encodeL16(encoded.data(), encoded.size(),
                                  edge.data(), 4, 1, 1, 0, ssrc);
  const auto edgeView = decodeHeader(encoded.data(), edgeSize, 1);
  assert(edgeView);
  assert(decodeL16(*edgeView, edgeDecoded.data(), edgeDecoded.size(), 1));
  assert(edgeDecoded[0] == 32767.0f / 32768.0f);
  assert(edgeDecoded[1] == 32767.0f / 32768.0f);
  assert(edgeDecoded[2] == -1.0f);
  assert(edgeDecoded[3] == 32767.0f / 32768.0f);


  // Reorder packets arriving 101,100,102 without an audio-thread lock.
  JitterBuffer reordering(2,8,3);
  std::size_t n1=0,n2=0,n3=0;
  const auto a=packet(101,.2f,.3f,n1);
  const auto b=packet(100,.4f,.5f,n2);
  const auto c=packet(102,.6f,.7f,n3);
  assert(reordering.push(a.data(),n1));
  assert(reordering.push(b.data(),n2));
  assert(reordering.push(c.data(),n3));
  assert(!reordering.push(c.data(),n3));
  assert(reordering.duplicates()==1);
  std::array<float,16> dest{};
  assert(reordering.pop(dest.data(),dest.size()));
  assert(approx(dest[0],.4f));
  assert(reordering.pop(dest.data(),dest.size()));
  assert(approx(dest[0],.2f));
  assert(reordering.pop(dest.data(),dest.size()));
  assert(approx(dest[0],.6f));

  // Dropout should yield silence rather than stale output buffer content.
  JitterBuffer lossy(2,8,2);
  std::size_t l1=0,l2=0;
  const auto d=packet(2000,.1f,.1f,l1);
  const auto e=packet(2002,.9f,.9f,l2);
  assert(lossy.push(d.data(),l1));
  assert(lossy.push(e.data(),l2));
  assert(lossy.pop(dest.data(),dest.size()));
  assert(approx(dest[0],.1f));
  dest.fill(.5f);
  assert(!lossy.pop(dest.data(),dest.size()));
  assert(lossy.underflows()==1);
  for(auto x:dest)assert(x==0.f);
  assert(lossy.pop(dest.data(),dest.size()));
  assert(approx(dest[0],.9f));

  // A different stream SSRC must not silently merge into the active stream.
  auto other=d;
  write32(other.data()+8,ssrc+1);
  assert(!lossy.push(other.data(),l1));
  // Re-reading a packet outside the active sequence window is rejected.
  assert(!lossy.push(d.data(),l1));
  assert(lossy.latePackets()==1);

  JitterBuffer bounded(2,8,2);
  const auto near = packet(65535,.25f,.25f,n1);
  const auto next = packet(0,.5f,.5f,n2);
  const auto far = packet(63,.75f,.75f,n3);
  assert(bounded.push(near.data(),n1));
  assert(!bounded.push(far.data(),n3));
  assert(bounded.overflows()==1);
  assert(bounded.queued()==1);
  assert(bounded.push(next.data(),n2));
  assert(bounded.pop(dest.data(),dest.size()));
  assert(approx(dest[0],.25f));
  assert(bounded.pop(dest.data(),dest.size()));
  assert(approx(dest[0],.5f));
  JitterBuffer startup(2,8,2);
  assert(startup.push(far.data(),n3));
  assert(!startup.push(near.data(),n1));
  assert(startup.queued()==1);

  JitterBuffer buffer(2,8,3);
  dest.fill(1.f);
  assert(!buffer.pop(dest.data(),dest.size()));
  for(auto x:dest)assert(x==0.f);

  std::cout << "MIXSPAN_RTP_L16_TESTS_OK codec=48k-l16 channels=2"
               " reorder=pass silence-on-drop=pass duplicates=pass"
               " stream-isolation=pass\n";
}
