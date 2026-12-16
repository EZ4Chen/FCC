#include <cuda_runtime.h>
#include "cuda/guide.hpp"
#include <string>

namespace guide {
namespace {
void check(cudaError_t status){
    if(status!=cudaSuccess)throw std::runtime_error(std::string("CUDA guide: ")+cudaGetErrorString(status));
}

// One block per connection, with a local work list of improving labels.
// Different parents can relax the same state. Append it only once per
// wave and read its best distance after the block-wide barrier.
struct Offer {
    int *dist,*queued,*next,*count;
    int wave;
    __device__ void operator()(int z,int cost)const{
        if(atomicMin(dist+z,cost)>cost&&atomicExch(queued+z,wave)!=wave)
            next[atomicAdd(count,1)]=z;
    }
};

__global__ void paths(Grid board,int n,const Request* jobs,int* output,int* workspace){
    const int id=blockIdx.x, lane=threadIdx.x, step=blockDim.x;
    const Request job=jobs[id];
    int* dist=output+id*n;
    int* queued=workspace+id*n*3;
    int* now=queued+n;
    int* next=now+n;
    __shared__ int count;
    for(int z=lane;z<n;z+=step){dist[z]=unreachable;queued[z]=0;}
    if(!lane)count=0;
    __syncthreads();
    if(lane<4&&(lane+2)%4!=job.end){
        int z=4*job.b+lane;
        dist[z]=0;
        now[atomicAdd(&count,1)]=z;
    }
    __syncthreads();
    for(int wave=1;;wave++){
        int end=count;
        __syncthreads();
        if(!end)break;
        if(!lane)count=0;
        __syncthreads();
        Offer offer{dist,queued,next,&count,wave};
        for(int i=lane;i<end;i+=step){
            int z=now[i];
            board.back(z,atomicAdd(dist+z,0),job,offer);
        }
        __syncthreads();
        int* temp=now;now=next;next=temp;
    }
}

}

struct CudaWorkspace::Scratch {
    cudaStream_t stream{};
    unsigned char* data=nullptr;
    size_t bytes=0;
    Scratch(){check(cudaStreamCreateWithFlags(&stream,cudaStreamNonBlocking));}
    cudaError_t release() noexcept {
        auto freed=data?cudaFree(data):cudaSuccess;
        auto destroyed=stream?cudaStreamDestroy(stream):cudaSuccess;
        data=nullptr;stream=nullptr;bytes=0;
        return freed!=cudaSuccess?freed:destroyed;
    }
    ~Scratch(){release();}
    void reserve(size_t size){
        if(size<=bytes)return;
        if(data){check(cudaFree(data));data=nullptr;bytes=0;}
        check(cudaMalloc(&data,size));
        bytes=size;
    }
};

CudaWorkspace::CudaWorkspace()=default;
CudaWorkspace::~CudaWorkspace()=default;
void CudaWorkspace::close(){
    if(!storage)return;
    auto status=storage->release();
    storage.reset();
    check(status);
}

// An installed CUDA runtime alone does not ensure that this build's
// distance kernel is loadable on the active device.
extern "C" __declspec(dllexport) int fcc_cuda_available_v1() noexcept{
    cudaFuncAttributes attributes{};
    return cudaFuncGetAttributes(&attributes,paths)==cudaSuccess;
}

void CudaWorkspace::run(Grid board,int cells,const Request* jobs,int count,int* out){
    if(count<=0)return;
    if(!storage)storage=std::make_unique<Scratch>();
    auto& scratch=*storage;
    size_t states=size_t(cells)*4;
    // Stream large jobs through bounded tiles rather than allocating all
    // per-connection queues simultaneously on every host worker.
    size_t cost=states*sizeof(int)*4+sizeof(Request);
    int batch=std::min(count,int(std::max(size_t{1},(size_t{64}<<20)/cost)));
    scratch.reserve(batch*cost+cells);
    int* labels=reinterpret_cast<int*>(scratch.data);
    int* workspace=labels+batch*states;
    auto* list=reinterpret_cast<Request*>(workspace+3*batch*states);
    auto* wall=reinterpret_cast<unsigned char*>(list+batch);
    auto stream=scratch.stream;
    check(cudaMemcpyAsync(wall,board.wall,cells,cudaMemcpyHostToDevice,stream));
    board.wall=wall;
    for(int j=0;j<count;j+=batch){
        int n=std::min(batch,count-j);
        check(cudaMemcpyAsync(list,jobs+j,n*sizeof(Request),cudaMemcpyHostToDevice,stream));
        paths<<<n,128,0,stream>>>(board,int(states),list,labels,workspace);
        check(cudaGetLastError());
        check(cudaMemcpyAsync(out+j*states,labels,n*states*sizeof(int),cudaMemcpyDeviceToHost,stream));
    }
    check(cudaStreamSynchronize(stream));
}
}
