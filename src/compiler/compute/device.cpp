#include "compute/device.hpp"
#include "search/parallel.hpp"
#include <cstdlib>
#include <cstring>
#include <span>
#include <limits>

#ifdef FCC_VULKAN
#include <vulkan/vulkan.h>
#include "outlets.inc"
#include "reverse.inc"
#endif

namespace compute {
namespace {
using namespace physical;
using namespace std;
string selection(){
#ifdef _MSC_VER
    char* value=nullptr;size_t length=0;
    if(_dupenv_s(&value,&length,"FCC_COMPUTE"))throw runtime_error("FCC_COMPUTE");
    string result=value?value:"cpu";free(value);return result;
#else
    auto value=getenv("FCC_COMPUTE");return value?value:"cpu";
#endif
}
const string& backend(){
    static const string choice=selection();
#ifndef FCC_VULKAN
    if(choice!="cpu")throw runtime_error("FCC_COMPUTE requires a Vulkan build");
#endif
    return choice;
}
#ifdef FCC_VULKAN
void check(VkResult status){
    if(status!=VK_SUCCESS)throw runtime_error("Vulkan compute error "+to_string(status));
}
struct Device {
    mutex serial;
    VkInstance instance{};
    VkPhysicalDevice adapter{};
    VkPhysicalDeviceProperties properties{};
    VkDevice device{};
    VkQueue queue{};
    VkCommandPool commands{};
    VkCommandBuffer cmd{};
    VkFence fence{};
    VkDescriptorSetLayout bindings{};
    VkPipelineLayout layout{};
    VkDescriptorPool pool{};
    VkDescriptorSet set{};
    VkPipeline masks{},reverse{};
    VkBuffer buffer{};
    VkDeviceMemory memory{};
    uint32_t* mapped=nullptr;
    vector<uint32_t> shadow;
    size_t capacity=0;
    struct Params {int n,w,reach,offset;};

    void init(const string& choice){
        VkInstanceCreateInfo ci{};ci.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        check(vkCreateInstance(&ci,nullptr,&instance));
        uint32_t count=0;
        check(vkEnumeratePhysicalDevices(instance,&count,nullptr));
        vector<VkPhysicalDevice> devices(count);
        check(vkEnumeratePhysicalDevices(instance,&count,devices.data()));
        if(choice!="vulkan"&&!choice.starts_with("vulkan:"))throw runtime_error("FCC_COMPUTE expects cpu or vulkan[:device name]");
        uint32_t family=0;
        for(auto candidate:devices){
            VkPhysicalDeviceProperties props;
            vkGetPhysicalDeviceProperties(candidate,&props);
            if(choice!="vulkan"&&string(props.deviceName).find(choice.substr(7))==string::npos)continue;
            uint32_t n=0;vkGetPhysicalDeviceQueueFamilyProperties(candidate,&n,nullptr);
            vector<VkQueueFamilyProperties> families(n);
            vkGetPhysicalDeviceQueueFamilyProperties(candidate,&n,families.data());
            for(uint32_t i=0;i<n;i++)if(families[i].queueFlags&VK_QUEUE_COMPUTE_BIT){
                if(!adapter||props.deviceType==VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU){
                    family=i;adapter=candidate;properties=props;
                }
                break;
            }
        }
        if(!adapter)throw runtime_error("No matching Vulkan compute device: "+choice);
        float priority=1;
        VkDeviceQueueCreateInfo q{};q.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        q.queueFamilyIndex=family;q.queueCount=1;q.pQueuePriorities=&priority;
        VkDeviceCreateInfo info{};info.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        info.queueCreateInfoCount=1;info.pQueueCreateInfos=&q;
        check(vkCreateDevice(adapter,&info,nullptr,&device));
        vkGetDeviceQueue(device,family,0,&queue);
        VkCommandPoolCreateInfo cp{};cp.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        cp.queueFamilyIndex=family;cp.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        check(vkCreateCommandPool(device,&cp,nullptr,&commands));
        VkCommandBufferAllocateInfo infoCmd{};infoCmd.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        infoCmd.commandPool=commands;infoCmd.commandBufferCount=1;
        check(vkAllocateCommandBuffers(device,&infoCmd,&cmd));
        VkFenceCreateInfo fi{};fi.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        check(vkCreateFence(device,&fi,nullptr,&fence));
        VkDescriptorSetLayoutBinding binding{0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
        VkDescriptorSetLayoutCreateInfo bi{};bi.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        bi.bindingCount=1;bi.pBindings=&binding;
        check(vkCreateDescriptorSetLayout(device,&bi,nullptr,&bindings));
        VkPushConstantRange pc{VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(Params)};
        VkPipelineLayoutCreateInfo li{};li.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        li.setLayoutCount=1;li.pSetLayouts=&bindings;li.pushConstantRangeCount=1;li.pPushConstantRanges=&pc;
        check(vkCreatePipelineLayout(device,&li,nullptr,&layout));
        VkDescriptorPoolSize slot{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1};
        VkDescriptorPoolCreateInfo pi{};pi.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pi.maxSets=1;pi.poolSizeCount=1;pi.pPoolSizes=&slot;
        check(vkCreateDescriptorPool(device,&pi,nullptr,&pool));
        VkDescriptorSetAllocateInfo di{};di.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        di.descriptorPool=pool;di.descriptorSetCount=1;di.pSetLayouts=&bindings;
        check(vkAllocateDescriptorSets(device,&di,&set));
        masks=pipeline(outletsCode);reverse=pipeline(reverseCode);
    }
    VkPipeline pipeline(span<const uint32_t> code){
        VkShaderModuleCreateInfo mi{};mi.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        mi.codeSize=code.size_bytes();mi.pCode=code.data();
        VkShaderModule module;
        check(vkCreateShaderModule(device,&mi,nullptr,&module));
        VkComputePipelineCreateInfo pi{};pi.sType=VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        pi.layout=layout;pi.stage.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        pi.stage.module=module;pi.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT;pi.stage.pName="main";
        VkPipeline result{};
        auto status=vkCreateComputePipelines(device,VK_NULL_HANDLE,1,&pi,nullptr,&result);
        vkDestroyShaderModule(device,module,nullptr);check(status);
        return result;
    }
    void release(){
        if(mapped)vkUnmapMemory(device,memory);
        vkDestroyBuffer(device,buffer,nullptr);
        vkFreeMemory(device,memory,nullptr);
        buffer={};memory={};mapped=nullptr;capacity=0;shadow.clear();
    }
    ~Device(){
        if(device){
            vkDeviceWaitIdle(device);release();
            vkDestroyPipeline(device,masks,nullptr);vkDestroyPipeline(device,reverse,nullptr);
            vkDestroyPipelineLayout(device,layout,nullptr);
            vkDestroyDescriptorPool(device,pool,nullptr);
            vkDestroyDescriptorSetLayout(device,bindings,nullptr);
            vkDestroyFence(device,fence,nullptr);vkDestroyCommandPool(device,commands,nullptr);
            vkDestroyDevice(device,nullptr);
        }
        if(instance)vkDestroyInstance(instance,nullptr);
    }
    void reserve(size_t words){
        if(words<=capacity)return;
        size_t limit=properties.limits.maxStorageBufferRange/4;
        if(words>limit)throw runtime_error("Vulkan routing buffer exceeds device range");
        size_t next=min(limit,max(words,capacity*2));
        release();
        VkBufferCreateInfo bi{};bi.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bi.size=next*4;bi.usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        check(vkCreateBuffer(device,&bi,nullptr,&buffer));
        VkMemoryRequirements requirements;
        vkGetBufferMemoryRequirements(device,buffer,&requirements);
        VkPhysicalDeviceMemoryProperties caps;
        vkGetPhysicalDeviceMemoryProperties(adapter,&caps);
        VkMemoryAllocateInfo ai{};ai.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        ai.allocationSize=requirements.size;ai.memoryTypeIndex=UINT32_MAX;
        constexpr auto need=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        for(uint32_t i=0;i<caps.memoryTypeCount;i++){
            auto flags=caps.memoryTypes[i].propertyFlags;
            if(!(requirements.memoryTypeBits&(1u<<i))||(flags&need)!=need)continue;
            ai.memoryTypeIndex=i;
            if(flags&VK_MEMORY_PROPERTY_HOST_CACHED_BIT)break;
        }
        if(ai.memoryTypeIndex==UINT32_MAX)throw runtime_error("Vulkan needs coherent mapped storage");
        check(vkAllocateMemory(device,&ai,nullptr,&memory));
        check(vkBindBufferMemory(device,buffer,memory,0));
        void* ptr=nullptr;check(vkMapMemory(device,memory,0,VK_WHOLE_SIZE,0,&ptr));
        mapped=static_cast<uint32_t*>(ptr);
        VkDescriptorBufferInfo range{buffer,0,VK_WHOLE_SIZE};
        VkWriteDescriptorSet write{};write.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet=set;write.descriptorCount=1;write.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        write.pBufferInfo=&range;
        vkUpdateDescriptorSets(device,1,&write,0,nullptr);
        capacity=next;
    }
    void upload(guide::Grid board,int n){
        auto* stats=ParallelWork::current;
        Timer timing(stats?&stats->upload:nullptr);
        size_t old=shadow.size();
        shadow.resize((n+31)/32);
        for(size_t i=0;i<shadow.size();++i){
            uint32_t word=0;
            for(int p=int(i*32),k=0;k<32&&p+k<n;++k)
                word|=uint32_t(board.wall[p+k]!=0)<<k;
            if(i<old&&shadow[i]==word)continue;
            shadow[i]=word;mapped[i]=word;
            if(stats)stats->uploaded+=4;
        }
    }
    void submit(VkPipeline pipeline,Params params,uint32_t groups){
        auto* stats=ParallelWork::current;
        Timer timing(stats?&stats->compute:nullptr);
        if(stats)++stats->dispatches;
        check(vkResetCommandBuffer(cmd,0));
        VkCommandBufferBeginInfo begin{};begin.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        check(vkBeginCommandBuffer(cmd,&begin));
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipeline);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,layout,0,1,&set,0,nullptr);
        vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(params),&params);
        uint32_t x=min(groups,properties.limits.maxComputeWorkGroupCount[0]);
        vkCmdDispatch(cmd,x,1+(groups-1)/x,1);
        VkMemoryBarrier barrier{};barrier.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        barrier.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,
            0,1,&barrier,0,nullptr,0,nullptr);
        check(vkEndCommandBuffer(cmd));
        VkSubmitInfo info{};info.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO;
        info.commandBufferCount=1;info.pCommandBuffers=&cmd;
        check(vkResetFences(device,1,&fence));
        check(vkQueueSubmit(queue,1,&info,fence));
        check(vkWaitForFences(device,1,&fence,VK_TRUE,UINT64_MAX));
    }
};
Device& gpu(){
    static auto instance=[]{
        auto d=make_unique<Device>();
        d->init(backend());return d;
    }();
    return *instance;
}
#endif
}
std::string deviceName(){
    if(backend()=="cpu")return "cpu";
#ifdef FCC_VULKAN
    return gpu().properties.deviceName;
#else
    throw std::runtime_error("Vulkan not built");
#endif
}

std::vector<uint32_t> outlets(guide::Grid b,int n){
    int chunks=(b.range+30)/32;
    std::vector<uint32_t> out(4ULL*n*chunks);
    if(out.empty())return out;
#ifdef FCC_VULKAN
    if(backend()!="cpu"){
        auto* stats=ParallelWork::current;
        Timer waiting(stats?&stats->queue:nullptr);
        auto& d=gpu();std::lock_guard lock(d.serial);waiting.stop();
        int offset=(n+31)/32;
        d.reserve(offset+out.size());d.upload(b,n);
        d.submit(d.masks,{n,b.stride,b.range,offset},uint32_t((out.size()+127)/128));
        Timer copying(stats?&stats->readback:nullptr);
        std::memcpy(out.data(),d.mapped+offset,out.size()*4);
        if(stats)stats->downloaded+=out.size()*4;
        return out;
    }
#else
    (void)backend();
#endif
    // Rolling windows along each axis. The padded board bounds any
    // transition of a reachable state. Outside the array is always closed.
    int steps[]={-b.stride,1,b.stride,-1};
    auto free=[&](int p){return p>=0&&p<n&&!b.wall[p];};
    for(int h=0;h<4;++h){
        int step=steps[h];
        for(int c=0;c<chunks;++c){
            auto row=out.data()+(4*c+h)*n;
            int start=2+32*c;
            uint32_t mask=UINT32_MAX>>(31-std::min(31,b.range-start));
            for(int i=0;i<n;++i){
                int p=step>0?n-1-i:i,u=p+step*start;
                uint32_t tail=p+step>=0&&p+step<n?row[p+step]:0;
                row[p]=((tail<<1)|uint32_t(free(u)&&free(u+step)))&mask;
            }
        }
    }
    return out;
}
void reverseLabels(guide::Grid b,int n,const Request* jobs,int count,int* out){
    if(backend()=="cpu"){guide::cpu(b,n,jobs,count,out);return;}
#ifdef FCC_VULKAN
    auto* stats=ParallelWork::current;
    Timer waiting(stats?&stats->queue:nullptr);
    auto& d=gpu();std::lock_guard lock(d.serial);waiting.stop();
    int offset=(n+31)/32;
    size_t words=16ULL*n+3;
    size_t limit=std::min<size_t>(d.properties.limits.maxStorageBufferRange/4,32ULL<<20);
    if(words+offset>limit)throw std::runtime_error("Reverse labels exceed Vulkan storage range");
    int batch=int(std::min<size_t>({size_t(count),(limit-offset)/words,d.properties.limits.maxComputeWorkGroupCount[0]}));
    d.reserve(offset+words*batch);d.upload(b,n);
    for(int first=0;first<count;first+=batch){
        int size=std::min(batch,count-first);
        Timer transfer(stats?&stats->upload:nullptr);
        for(int j=0;j<size;++j){
            auto& t=jobs[first+j];
            auto p=d.mapped+offset+3*j;
            p[0]=t.a;p[1]=t.b;p[2]=t.end;
        }
        if(stats)stats->uploaded+=12LL*size;
        transfer.stop();
        d.submit(d.reverse,{n,b.stride,b.range,offset},size);
        Timer copying(stats?&stats->readback:nullptr);
        for(int j=0;j<size;++j){
            std::memcpy(out,d.mapped+offset+3*size+16ULL*n*j,16ULL*n);
            out+=4*n;
        }
        if(stats)stats->downloaded+=16LL*n*size;
    }
#endif
}
}
