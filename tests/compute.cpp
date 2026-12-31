#include "compute/device.hpp"
#include "search/parallel.hpp"
#include <iostream>
using namespace std;

int main(){
    try{
        cout<<compute::deviceName()<<endl;
        physical::ParallelWork counters;
        physical::Team team(1);
        physical::ParallelWork::Scope scope(counters,team);
        for(int reach:{4,40,40,9,1}){
            int pad=reach+2,w=2*pad+13,n=w*w;
            vector<unsigned char> wall(n,1);
            int a=pad*w+pad,b=a+11*w+11;
            for(int y=0;y<13;y++)for(int x=0;x<13;x++)
                wall[a+y*w+x]=((x*7+y*13)%11==1);
            guide::Grid board{wall.data(),w,reach};
            for(int pass=0;pass<2;pass++){
                wall[a+2*w+1]^=1;
                auto mask=compute::outlets(board,n);
                int steps[]={-w,1,w,-1};
                for(int h=0;h<4;++h)for(int p=0;p<n;p++)for(int len=2;len<=reach;len++){
                    int u=p+len*steps[h],q=u+steps[h];
                    bool open=u>=0&&q>=0&&u<n&&q<n&&!wall[u]&&!wall[q];
                    if(bool((mask[(4*((len-2)/32)+h)*n+p]>>((len-2)%32))&1)!=open)
                        throw runtime_error("ordinary outlet mismatch");
                }
                vector<Request> jobs;
                for(int h=0;h<4;h++)jobs.push_back({a,1,b,h,1,1,-1,0,0});
                vector<int> expected(4*n*jobs.size()),actual(expected.size());
                guide::cpu(board,n,jobs.data(),int(jobs.size()),expected.data());
                compute::reverseLabels(board,n,jobs.data(),int(jobs.size()),actual.data());
                if(actual!=expected)throw runtime_error("reverse label mismatch");
            }
        }
        cout<<"outlets and labels match, submissions="<<counters.dispatches<<endl;
    }catch(const exception& e){cerr<<e.what()<<endl;return 1;}
}
