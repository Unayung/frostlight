#[path = "../build_profile.rs"]
mod build_profile;

fn main() {
    build_profile::configure("..");
}
