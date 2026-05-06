import SwiftUI

struct ContentView: View {
    @StateObject private var manager = ToothbrushManager()
    
    var body: some View {
        VStack(spacing: 30) {
            Text("Toothbrush App")
                .font(.largeTitle)
                .fontWeight(.bold)
            
            if manager.isConnected {
                connectedView
            } else {
                disconnectedView
            }
        }
        .padding()
        .animation(.default, value: manager.isConnected)
    }
    
    @ViewBuilder
    private var disconnectedView: some View {
        VStack(spacing: 20) {
            Image(systemName: "antenna.radiowaves.left.and.right")
                .font(.system(size: 60))
                .foregroundColor(.blue)
            
            Text("Scanning for Toothbrush...")
                .font(.headline)
            
            Text("Make sure the dev kit is powered on and advertising.")
                .multilineTextAlignment(.center)
                .foregroundColor(.secondary)
        }
    }
    
    @ViewBuilder
    private var connectedView: some View {
        VStack(spacing: 20) {
            HStack {
                Image(systemName: "checkmark.circle.fill")
                    .foregroundColor(.green)
                Text("Connected")
                    .fontWeight(.bold)
            }
            .padding()
            .background(Color.green.opacity(0.1))
            .cornerRadius(10)
            
            Divider()
            
            // State
            VStack(alignment: .leading, spacing: 15) {
                Text("Live State")
                    .font(.headline)
                
                LabeledContent("Mode", value: "\(manager.state.mode)")
                LabeledContent("Quadrant", value: "\(manager.state.quadrant) of 4")
                LabeledContent("Elapsed Time", value: "\(manager.state.elapsedSeconds) s")
            }
            .padding()
            .background(Color.gray.opacity(0.1))
            .cornerRadius(10)
            
            Divider()
            
            // Duration Config
            VStack(alignment: .leading, spacing: 15) {
                Text("Configuration")
                    .font(.headline)
                
                HStack {
                    Text("Duration:")
                    Spacer()
                    Text("\(manager.configuredDuration) s")
                        .bold()
                }
                
                HStack {
                    Button("- 30s") {
                        let new = max(30, manager.configuredDuration - 30)
                        manager.setDuration(new)
                    }
                    .buttonStyle(.bordered)
                    
                    Spacer()
                    
                    Button("+ 30s") {
                        let new = min(600, manager.configuredDuration + 30)
                        manager.setDuration(new)
                    }
                    .buttonStyle(.bordered)
                }
            }
            .padding()
            .background(Color.gray.opacity(0.1))
            .cornerRadius(10)
        }
    }
}

#Preview {
    ContentView()
}
